package server

import (
	"errors"
	"fmt"
	"sync"
	"testing"
	"time"

	"github.com/gorilla/websocket"
	"golangsignaling/internal/storage"
)

type memoryTranscriptStore struct {
	mu      sync.Mutex
	records map[string][]storage.TranscriptRecord
	fail    bool
}

func (store *memoryTranscriptStore) AppendTranscript(session storage.MeetingSession, record storage.TranscriptRecord) (storage.TranscriptRecord, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return record, false, errors.New("unavailable")
	}
	for _, existing := range store.records[session.ID] {
		if existing.RunID == record.RunID && existing.MsgID == record.MsgID {
			if existing.Content != record.Content {
				return record, false, storage.ErrTranscriptConflict
			}
			return existing, false, nil
		}
	}
	record.SessionID, record.Seq, record.TS = session.ID, int64(len(store.records[session.ID])+1), time.Now().UnixMilli()
	store.records[session.ID] = append(store.records[session.ID], record)
	return record, true, nil
}

func (store *memoryTranscriptStore) ReadTranscript(session string, after int64, through *int64, limit int) (storage.TranscriptPage, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	page := storage.TranscriptPage{Messages: []storage.TranscriptRecord{}, NextSeq: after, ThroughSeq: int64(len(store.records[session]))}
	if through != nil {
		page.ThroughSeq = *through
	}
	if after > page.ThroughSeq || page.ThroughSeq > int64(len(store.records[session])) {
		return page, storage.ErrChatCursor
	}
	for _, record := range store.records[session] {
		if record.Seq > after && record.Seq <= page.ThroughSeq && len(page.Messages) < limit {
			page.Messages = append(page.Messages, record)
			page.NextSeq = record.Seq
		}
	}
	page.HasMore = page.NextSeq < page.ThroughSeq
	return page, nil
}

func transcriptRead(test *testing.T, connection *websocket.Conn, kind string) map[string]any {
	test.Helper()
	_ = connection.SetReadDeadline(time.Now().Add(5 * time.Second))
	for {
		var message map[string]any
		if err := connection.ReadJSON(&message); err != nil {
			test.Fatal(err)
		}
		if message["type"] == kind {
			return message
		}
		if message["type"] != "members" && message["type"] != "recorder_members" {
			test.Fatalf("expected %s, got %v", kind, message)
		}
	}
}

func TestTranscriptAuthorityPersistenceAndHistory(test *testing.T) {
	hub, host, _, hostConnection, guestConnection, anonymous := recorderFixture(test)
	store := &memoryTranscriptStore{records: make(map[string][]storage.TranscriptRecord)}
	hub.transcriptStore = store
	grant, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		test.Fatal(code)
	}
	worker := anonymous()
	chatSend(test, worker, map[string]any{"type": "recorder_attach", "token": grant["token"]})
	transcriptRead(test, worker, "recorder_ready")
	chatSend(test, worker, map[string]any{"type": "recorder_status", "run_id": grant["run_id"], "state": "receiving"})
	chatSend(test, worker, map[string]any{"type": "ping"})
	transcriptRead(test, worker, "pong")
	hub.mu.RLock()
	request := transcriptSubmission{Type: "recorder_record", RunID: grant["run_id"].(string), MsgID: fmt.Sprintf("%032x", 1), Stream: host.info.Stream, Generation: host.info.RTCSession, TrackID: "track", Kind: "speech", Text: "真实讨论内容", StartMS: time.Now().UnixMilli(), DurationMS: 5000}
	session := host.meeting.ID
	workerClient := hub.recorders["room1"].worker
	hub.mu.RUnlock()
	chatSend(test, hostConnection, request)
	if reply := transcriptRead(test, hostConnection, "recorder_record_ack"); reply["code"] != "recorder_not_active" {
		test.Fatal(reply)
	}
	for index := 1; index <= 3; index++ {
		request.MsgID = fmt.Sprintf("%032x", index)
		chatSend(test, worker, request)
		if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["code"] != "" || reply["seq"] != float64(index) {
			test.Fatal(reply)
		}
		if record := transcriptRead(test, hostConnection, "transcript"); record["user"] != "alice" || record["content"] != request.Text {
			test.Fatal(record)
		}
		transcriptRead(test, guestConnection, "transcript")
	}
	chatSend(test, worker, request)
	if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["seq"] != float64(3) {
		test.Fatal(reply)
	}
	request.Text = "changed"
	chatSend(test, worker, request)
	if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["code"] != "message_conflict" {
		test.Fatal(reply)
	}
	request.Generation = "wrong-generation"
	chatSend(test, worker, request)
	if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["code"] != "source_not_authorized" {
		test.Fatal(reply)
	}
	chatSend(test, guestConnection, chatHistoryRequest{Type: "transcript_history", Room: "room1", SessionID: session, Limit: 2, RequestID: "first"})
	page := transcriptRead(test, guestConnection, "transcript_history")
	if page["has_more"] != true || page["next_seq"] != float64(2) || page["through_seq"] != float64(3) {
		test.Fatal(page)
	}
	through := int64(3)
	chatSend(test, guestConnection, chatHistoryRequest{Type: "transcript_history", Room: "room1", SessionID: session, AfterSeq: 2, ThroughSeq: &through, Limit: 2, RequestID: "next"})
	if page = transcriptRead(test, guestConnection, "transcript_history"); page["has_more"] != false || page["next_seq"] != float64(3) {
		test.Fatal(page)
	}
	chatSend(test, guestConnection, chatHistoryRequest{Type: "transcript_history", Room: "other", SessionID: session, RequestID: "bad"})
	if reply := transcriptRead(test, guestConnection, "transcript_history_error"); reply["code"] != "session_mismatch" {
		test.Fatal(reply)
	}
	if _, code = hub.prepareRecorder(host, "stop"); code != "" {
		test.Fatal(code)
	}
	if _, _, code = hub.transcriptIdentity(workerClient, request); code != "recorder_not_active" {
		test.Fatal(code)
	}
}

func TestTranscriptGapAndDatabaseFailure(test *testing.T) {
	hub, host, _, hostConnection, guestConnection, anonymous := recorderFixture(test)
	store := &memoryTranscriptStore{records: make(map[string][]storage.TranscriptRecord), fail: true}
	hub.transcriptStore = store
	grant, _ := hub.prepareRecorder(host, "prepare")
	worker := anonymous()
	chatSend(test, worker, map[string]any{"type": "recorder_attach", "token": grant["token"]})
	transcriptRead(test, worker, "recorder_ready")
	chatSend(test, worker, map[string]any{"type": "recorder_status", "run_id": grant["run_id"], "state": "receiving"})
	chatSend(test, worker, map[string]any{"type": "ping"})
	transcriptRead(test, worker, "pong")
	hub.mu.RLock()
	request := transcriptSubmission{Type: "recorder_record", RunID: grant["run_id"].(string), MsgID: fmt.Sprintf("%032x", 1), Stream: host.info.Stream, Generation: host.info.RTCSession, TrackID: "track", Kind: "gap", Text: "invented speech", Reason: "asr_queue_full", StartMS: time.Now().UnixMilli()}
	hub.mu.RUnlock()
	chatSend(test, worker, request)
	if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["code"] != "storage_unavailable" {
		test.Fatal(reply)
	}
	store.mu.Lock()
	store.fail = false
	store.mu.Unlock()
	chatSend(test, worker, request)
	if reply := transcriptRead(test, worker, "recorder_record_ack"); reply["seq"] != float64(1) {
		test.Fatal(reply)
	}
	if record := transcriptRead(test, hostConnection, "transcript"); record["kind"] != "gap" || record["content"] == request.Text {
		test.Fatal(record)
	}
	transcriptRead(test, guestConnection, "transcript")
}

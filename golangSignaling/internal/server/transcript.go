package server

import (
	"encoding/json"
	"errors"
	"regexp"
	"strings"
	"time"
	"unicode/utf8"

	"golangsignaling/internal/storage"
)

type meetingTranscriptStore interface {
	AppendTranscript(storage.MeetingSession, storage.TranscriptRecord) (storage.TranscriptRecord, bool, error)
	ReadTranscript(string, int64, *int64, int) (storage.TranscriptPage, error)
}

type transcriptSubmission struct {
	Type       string `json:"type"`
	RunID      string `json:"run_id"`
	MsgID      string `json:"msg_id"`
	Stream     string `json:"stream"`
	Generation string `json:"generation"`
	TrackID    string `json:"track_id"`
	Kind       string `json:"kind"`
	Text       string `json:"text"`
	Reason     string `json:"reason"`
	StartMS    int64  `json:"start_ms"`
	DurationMS int64  `json:"duration_ms"`
}

var transcriptIdentifier = regexp.MustCompile(`^[a-f0-9]{32}$`)

func (hub *Hub) transcriptIdentity(client *Client, request transcriptSubmission) (*meetingSession, storage.TranscriptRecord, string) {
	hub.mu.RLock()
	defer hub.mu.RUnlock()
	record := storage.TranscriptRecord{RunID: request.RunID, Generation: request.Generation, TrackID: request.TrackID, Kind: request.Kind, Reason: request.Reason, StartMS: request.StartMS, DurationMS: request.DurationMS}
	record.MsgID, record.Stream, record.Content = request.MsgID, request.Stream, strings.TrimSpace(request.Text)
	run := client.recorder
	if client.closing || run == nil || hub.recorders[run.meeting.Room] != run || run.worker != client || run.id != request.RunID || run.state != "receiving" {
		return nil, record, "recorder_not_active"
	}
	member := hub.findClientByRoomStreamLocked(run.meeting.Room, request.Stream)
	if member == nil || member.meeting != run.meeting || member.info.RTCSession != request.Generation || !member.info.Audio || member.closing || hub.memberBlockedLocked(run.meeting.Room, member.info.User) {
		return nil, record, "source_not_authorized"
	}
	record.User = member.info.User
	if !transcriptIdentifier.MatchString(request.MsgID) || request.TrackID == "" || len(request.TrackID) > 128 || request.StartMS < run.meeting.StartedMS-5000 || request.StartMS > time.Now().UnixMilli()+10000 || request.DurationMS < 0 || request.DurationMS > 30000 {
		return nil, record, "bad_args"
	}
	if request.Kind == "gap" {
		reasons := map[string]string{"asr_queue_full": "识别队列已满", "receive_stall": "音轨接收停顿", "capture_failed": "音轨读取中断", "asr_failed": "识别失败"}
		detail, allowed := reasons[request.Reason]
		if !allowed {
			return nil, record, "bad_args"
		}
		record.Content = "[转写缺口：" + detail + "]"
	} else if request.Kind != "speech" || request.Reason != "" || request.DurationMS < 100 || record.Content == "" || !utf8.ValidString(record.Content) || utf8.RuneCountInString(record.Content) > 2000 {
		return nil, record, "bad_args"
	}
	return run.meeting, record, ""
}

func (hub *Hub) handleTranscriptSubmission(client *Client, raw []byte) {
	var request transcriptSubmission
	if json.Unmarshal(raw, &request) != nil {
		return
	}
	meeting, record, code := hub.transcriptIdentity(client, request)
	created := false
	if code == "" && hub.transcriptStore == nil {
		code = "storage_unavailable"
	}
	if code == "" {
		lockedMeeting := meeting
		lockedMeeting.mu.Lock()
		meeting, record, code = hub.transcriptIdentity(client, request)
		if code == "" {
			var err error
			record, created, err = hub.transcriptStore.AppendTranscript(meeting.MeetingSession, record)
			if err != nil {
				code = "storage_unavailable"
				if errors.Is(err, storage.ErrTranscriptConflict) {
					code = "message_conflict"
				}
			}
		}
		lockedMeeting.mu.Unlock()
	}
	_ = client.sendJSON(map[string]any{"type": "recorder_record_ack", "run_id": request.RunID, "msg_id": request.MsgID, "code": code, "seq": record.Seq})
	if code != "" || !created {
		return
	}
	response := struct {
		Type string `json:"type"`
		Room string `json:"room"`
		storage.TranscriptRecord
	}{Type: "transcript", Room: meeting.Room, TranscriptRecord: record}
	for _, peer := range hub.clientsInRoom(meeting.Room) {
		if hub.inMeeting(peer, meeting) {
			_ = peer.sendJSON(response)
		}
	}
}

func (hub *Hub) handleTranscriptHistory(client *Client, request chatHistoryRequest) {
	_, meeting, code := hub.chatIdentity(client, request.Room, request.SessionID)
	if code == "" && (request.SessionID == "" || request.AfterSeq < 0 || request.RequestID == "" || len(request.RequestID) > 128 || request.Limit < 0 || request.Limit > 100 || (request.ThroughSeq != nil && *request.ThroughSeq < request.AfterSeq)) {
		code = "bad_args"
	}
	if code == "" && hub.transcriptStore == nil {
		code = "storage_unavailable"
	}
	fail := func(code string) {
		_ = client.sendJSON(chatFailure{Type: "transcript_history_error", Code: code, Msg: "转写同步失败，可点击同步转写重试", RequestID: request.RequestID})
	}
	if code != "" {
		fail(code)
		return
	}
	limit := request.Limit
	if limit == 0 {
		limit = 100
	}
	meeting.mu.Lock()
	page, err := hub.transcriptStore.ReadTranscript(meeting.ID, request.AfterSeq, request.ThroughSeq, limit)
	meeting.mu.Unlock()
	if !hub.inMeeting(client, meeting) {
		return
	}
	if err != nil {
		code = "storage_unavailable"
		if errors.Is(err, storage.ErrChatCursor) {
			code = "bad_cursor"
		}
		fail(code)
		return
	}
	_ = client.sendJSON(struct {
		Type      string `json:"type"`
		Room      string `json:"room"`
		SessionID string `json:"session_id"`
		RequestID string `json:"request_id"`
		storage.TranscriptPage
	}{"transcript_history", meeting.Room, meeting.ID, request.RequestID, page})
}

package server

import (
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/gorilla/websocket"
	"golangsignaling/internal/config"
	"golangsignaling/internal/storage"
)

type memorySummaries struct {
	mu   sync.Mutex
	rows map[string][]storage.StageSummary
	fail bool
}

func (store *memorySummaries) FindSummary(session, key string) (storage.StageSummary, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	for _, record := range store.rows[session] {
		if record.RequestKey == key {
			return record, true, nil
		}
	}
	return storage.StageSummary{}, false, nil
}
func (store *memorySummaries) SaveSummary(session storage.MeetingSession, record storage.StageSummary) (storage.StageSummary, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return record, errors.New("unavailable")
	}
	record.ID, record.TS = int64(len(store.rows[session.ID])+1), time.Now().UnixMilli()
	record.Sources = []storage.SummarySource{{ID: "C1", User: "alice", Kind: "chat", Text: "report progress", TimeMS: 1}}
	store.rows[session.ID] = append(store.rows[session.ID], record)
	return record, nil
}
func (store *memorySummaries) ReadSummaries(session string, limit int) ([]storage.StageSummary, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	result := []storage.StageSummary{}
	for index := len(store.rows[session]) - 1; index >= 0 && len(result) < limit; index-- {
		result = append(result, store.rows[session][index])
	}
	return result, nil
}

func summaryResult() map[string]any {
	return map[string]any{"ok": true, "answer_status": "answered", "validation": map[string]string{"citation_status": "valid"}, "provider": "fixture", "model": "fixture",
		"summary":  storage.SummaryBody{Topics: []storage.SummaryPoint{{Text: "report progress", Refs: []string{"C1"}}}, Progress: []storage.SummaryPoint{}, Decisions: []storage.SummaryPoint{}, OpenQuestions: []storage.SummaryPoint{}},
		"coverage": []storage.SummaryCoverage{{Source: "chat", ThroughSeq: 1, ReadRecords: 1, Complete: true, TextComplete: true}, {Source: "transcript", Complete: true, TextComplete: true}}}
}

func summaryRead(test *testing.T, connection *websocket.Conn, kind string) map[string]any {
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
		if message["type"] != "members" && message["type"] != "meeting_summary_updated" {
			test.Fatalf("expected %s got %v", kind, message)
		}
	}
}

func summaryIdle(test *testing.T, hub *Hub) {
	test.Helper()
	deadline := time.Now().Add(time.Second)
	for {
		hub.mu.RLock()
		count := len(hub.aiJobs)
		hub.mu.RUnlock()
		if count == 0 {
			return
		}
		if time.Now().After(deadline) {
			test.Fatal("summary job did not finish")
		}
		time.Sleep(time.Millisecond)
	}
}

func TestSummarySharedHistoryAndIdempotentGeneration(test *testing.T) {
	hub, connect := chatFixture(test)
	store := &memorySummaries{rows: map[string][]storage.StageSummary{}}
	hub.summaryStore = store
	var calls atomic.Int32
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		calls.Add(1)
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		if payload["task"] != "summary" || len(payload["history"].([]any)) != 0 || payload["message"] == "private prompt" {
			test.Error("summary received private instructions")
		}
		_ = json.NewEncoder(writer).Encode(summaryResult())
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room")
	query := aiRequest{Type: "ai_request", RequestID: "summary-request", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Operation: "summary", Message: "private prompt"}
	chatSend(test, alice, query)
	result := summaryRead(test, alice, "ai_summary")
	if result["cached"] != false || result["summary"].(map[string]any)["actor_user"] != "alice" {
		test.Fatal(result)
	}
	summaryIdle(test, hub)
	bob := connect("bob")
	chatJoin(test, bob, "bob", "room")
	chatSend(test, bob, map[string]any{"type": "meeting_summary_history", "room": "room", "session_id": session, "request_id": "late-join"})
	history := summaryRead(test, bob, "meeting_summary_history")
	if len(history["summaries"].([]any)) != 1 || calls.Load() != 1 {
		test.Fatal("late reader triggered inference or lost saved summary")
	}
	chatSend(test, alice, query)
	if summaryRead(test, alice, "ai_summary")["cached"] != true {
		test.Fatal("same request was not cached")
	}
	summaryIdle(test, hub)
	if calls.Load() != 1 {
		test.Fatal("cached retry repeated model call")
	}
	chatSend(test, bob, query)
	if summaryRead(test, bob, "ai_error")["code"] != "summary_forbidden" {
		test.Fatal("member could generate")
	}
	query.History = []aiTurn{{Role: "user", Content: "private history"}}
	chatSend(test, alice, query)
	if summaryRead(test, alice, "ai_error")["code"] != "bad_args" {
		test.Fatal("private history accepted for shared generation")
	}
	chatSend(test, bob, map[string]any{"type": "meeting_summary_history", "room": "another", "session_id": session, "request_id": "wrong-room"})
	if summaryRead(test, bob, "meeting_summary_error")["code"] != "session_mismatch" {
		test.Fatal("cross room read allowed")
	}
}

func TestSummaryInvalidOutputAndStorageFailureDoNotPublish(test *testing.T) {
	for _, mode := range []string{"invalid-citation", "hidden-citation", "insufficient", "storage-failure"} {
		test.Run(mode, func(test *testing.T) {
			hub, connect := chatFixture(test)
			store := &memorySummaries{rows: map[string][]storage.StageSummary{}, fail: mode == "storage-failure"}
			hub.summaryStore = store
			backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
				result := summaryResult()
				if mode == "invalid-citation" {
					body := result["summary"].(storage.SummaryBody)
					body.Topics[0].Refs = []string{"C999"}
					result["summary"] = body
				}
				if mode == "hidden-citation" {
					body := result["summary"].(storage.SummaryBody)
					body.Topics[0].Text = "report progress [C1]"
					result["summary"] = body
				}
				if mode == "insufficient" {
					result["answer_status"] = "insufficient_evidence"
				}
				_ = json.NewEncoder(writer).Encode(result)
			}))
			defer backend.Close()
			hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL})
			alice := connect("alice")
			session := chatJoin(test, alice, "alice", "room")
			chatSend(test, alice, aiRequest{Type: "ai_request", RequestID: "generate", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Operation: "summary", Message: "summary"})
			response := summaryRead(test, alice, "ai_error")
			expected := map[string]string{"invalid-citation": "summary_validation_failed", "hidden-citation": "summary_validation_failed", "insufficient": "summary_insufficient_evidence", "storage-failure": "summary_storage_unavailable"}[mode]
			if response["code"] != expected {
				test.Fatal(response)
			}
			summaryIdle(test, hub)
			store.mu.Lock()
			count := len(store.rows[session])
			store.mu.Unlock()
			if count != 0 {
				test.Fatal("failed summary was stored")
			}
		})
	}
}

func TestSummaryCohostCanGenerate(test *testing.T) {
	hub, connect := chatFixture(test)
	hub.summaryStore = &memorySummaries{rows: map[string][]storage.StageSummary{}}
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		_ = json.NewEncoder(writer).Encode(summaryResult())
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL})
	alice, bob := connect("alice"), connect("bob")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	hub.mu.Lock()
	hub.roomCoHosts["room"] = map[string]struct{}{"room_bob": {}}
	hub.mu.Unlock()
	chatSend(test, bob, aiRequest{Type: "ai_request", RequestID: "cohost-summary", Room: "room", SessionID: session, ThreadID: strings.Repeat("b", 32), Mode: "meeting", Operation: "summary", Message: "summary"})
	result := summaryRead(test, bob, "ai_summary")
	if result["summary"].(map[string]any)["actor_user"] != "bob" {
		test.Fatal("cohost identity was not used")
	}
	summaryIdle(test, hub)
}

func TestSummaryRoleRevocationBeforeSave(test *testing.T) {
	hub, connect := chatFixture(test)
	store := &memorySummaries{rows: map[string][]storage.StageSummary{}}
	hub.summaryStore = store
	started, release := make(chan struct{}), make(chan struct{})
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		close(started)
		<-release
		_ = json.NewEncoder(writer).Encode(summaryResult())
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL})
	alice, bob := connect("alice"), connect("bob")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	chatSend(test, alice, aiRequest{Type: "ai_request", RequestID: "revoked", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Operation: "summary", Message: "summary"})
	select {
	case <-started:
	case <-time.After(time.Second):
		test.Fatal("model did not start")
	}
	hub.mu.Lock()
	hub.roomHostStream["room"] = "room_bob"
	hub.mu.Unlock()
	close(release)
	if summaryRead(test, alice, "ai_error")["code"] != "summary_forbidden" {
		test.Fatal("revoked host stored summary")
	}
	summaryIdle(test, hub)
	store.mu.Lock()
	defer store.mu.Unlock()
	if len(store.rows[session]) != 0 {
		test.Fatal("revoked generation persisted")
	}
}

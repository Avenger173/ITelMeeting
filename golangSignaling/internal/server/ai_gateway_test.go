package server

import (
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"golangsignaling/internal/config"
)

func TestGatewayKeepsAnswersPrivateAndDerivesIdentity(test *testing.T) {
	hub, connect := chatFixture(test)
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		if request.Header.Get("X-SmartMeet-Internal-Key") != strings.Repeat("k", 48) {
			test.Error("missing internal authentication")
		}
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		token, valid := payload["access_token"].(string)
		if request.URL.Path != "/meeting-agent" || !valid || len(token) != 52 || payload["user_id"] != nil || payload["room_id"] != nil || payload["assistant_mode"] != nil {
			test.Error("meeting request did not use a scoped capability")
		}
		var scope map[string]any
		response := agentCall(hub, token, "/agent/session", "")
		if response.Code != 200 || json.Unmarshal(response.Body.Bytes(), &scope) != nil || scope["room"] != "room" {
			test.Error("identity not derived from membership")
		}
		_ = json.NewEncoder(writer).Encode(map[string]any{"answer": "private reply", "provider": "fixture", "model": "fixture", "internal_key": "must-not-forward", "ok": false, "answer_status": "invalid_citations", "memory_eligible": false, "coverage": []any{}, "validation": map[string]any{"citation_status": "failed"}})
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
	alice, bob := connect("alice"), connect("bob")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	query := aiRequest{Type: "ai_request", RequestID: "one", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Message: "question"}
	for index := 0; index < 6; index++ {
		query.RequestID = fmt.Sprint(index)
		chatSend(test, alice, query)
		response := chatRead(test, alice, "ai_answer")
		if response["answer"] != "private reply" || response["internal_key"] != nil || response["request_id"] != query.RequestID {
			test.Fatal("private response envelope invalid")
		}
		if response["answer_status"] != "invalid_citations" || response["memory_eligible"] != false || response["ok"] != false || response["validation"] == nil {
			test.Fatal("gateway lost result quality metadata")
		}
		deadline := time.Now().Add(time.Second)
		for {
			hub.mu.RLock()
			remaining := len(hub.aiJobs)
			hub.mu.RUnlock()
			if remaining == 0 {
				break
			}
			if time.Now().After(deadline) {
				test.Fatal("job slot not released")
			}
			time.Sleep(time.Millisecond)
		}
	}
	chatSend(test, alice, query)
	if response := chatRead(test, alice, "ai_error"); response["code"] != "ai_user_rate_limited" {
		test.Fatal(response)
	}
	chatSend(test, bob, map[string]string{"type": "ping"})
	chatRead(test, bob, "pong")
	query.SessionID = "old-session"
	chatSend(test, bob, query)
	if response := chatRead(test, bob, "ai_error"); response["code"] != "session_mismatch" {
		test.Fatal(response)
	}
}

func TestGatewayCancellationStopsUpstreamWork(test *testing.T) {
	hub, connect := chatFixture(test)
	started, canceled := make(chan struct{}), make(chan struct{})
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		close(started)
		<-request.Context().Done()
		close(canceled)
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room")
	chatSend(test, alice, aiRequest{Type: "ai_request", RequestID: "one", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Message: "question"})
	select {
	case <-started:
	case <-time.After(time.Second):
		test.Fatal("upstream did not start")
	}
	chatSend(test, alice, map[string]string{"type": "agent_revoke"})
	select {
	case <-canceled:
	case <-time.After(2 * time.Second):
		test.Fatal("upstream was not canceled")
	}
	chatSend(test, alice, map[string]string{"type": "ping"})
	chatRead(test, alice, "pong")
}

func TestRetiredAssistantModesNeverReachUpstream(test *testing.T) {
	hub, connect := chatFixture(test)
	called := make(chan struct{}, 1)
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		called <- struct{}{}
		_ = json.NewEncoder(writer).Encode(map[string]any{"answer": "must not be called"})
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room")
	for _, mode := range []string{"general", "project"} {
		chatSend(test, alice, aiRequest{Type: "ai_request", RequestID: mode, Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: mode, Message: "question"})
		if response := chatRead(test, alice, "ai_error"); response["code"] != "assistant_mode_retired" {
			test.Fatal("legacy mode was not retired")
		}
	}
	select {
	case <-called:
		test.Fatal("retired mode reached the model service")
	default:
	}
	hub.mu.RLock()
	defer hub.mu.RUnlock()
	if len(hub.aiJobs) != 0 || len(hub.agentGrants) != 0 {
		test.Fatal("retired mode allocated a job or capability")
	}
}

func TestManagedRecorderDoesNotSendCredentialToHost(test *testing.T) {
	hub, _, _, host, _, _ := recorderFixture(test)
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		if payload["type"] != nil || payload["token"] == "" || payload["signal_url"] != "ws://127.0.0.1:9001" || request.Header.Get("X-SmartMeet-Internal-Key") == "" {
			test.Error("invalid internal recorder grant")
		}
		writer.WriteHeader(http.StatusAccepted)
		_ = json.NewEncoder(writer).Encode(map[string]any{"run_id": payload["run_id"], "state": "starting"})
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, MeetingURL: backend.URL, WorkerSignalURL: "ws://127.0.0.1:9001", InternalKey: strings.Repeat("k", 48)})
	chatSend(test, host, map[string]string{"type": "recorder_control", "action": "prepare", "request_id": "server-start"})
	response := chatRead(test, host, "recorder_result")
	if response["managed"] != true || response["state"] != "starting" || response["token"] != nil || response["request_id"] != "server-start" {
		test.Fatal("worker credential reached host")
	}
}

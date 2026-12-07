package server

import (
	"context"
	"encoding/json"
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

func waitAIIdle(test *testing.T, hub *Hub) {
	test.Helper()
	deadline := time.Now().Add(2 * time.Second)
	for time.Now().Before(deadline) {
		hub.mu.RLock()
		idle := len(hub.aiJobs) == 0 && len(hub.agentGrants) == 0
		hub.mu.RUnlock()
		if idle {
			return
		}
		time.Sleep(time.Millisecond)
	}
	test.Fatal("failed request retained an AI slot or capability")
}

func privateProbe(test *testing.T, peer *websocket.Conn, outsider bool) {
	test.Helper()
	chatSend(test, peer, map[string]string{"type": "ping"})
	_ = peer.SetReadDeadline(time.Now().Add(3 * time.Second))
	for {
		var message map[string]any
		if err := peer.ReadJSON(&message); err != nil {
			test.Fatal("business connection stopped responding")
		}
		kind, _ := message["type"].(string)
		if strings.HasPrefix(kind, "ai_") || (outsider && (kind == "chat" || kind == "wb")) {
			test.Fatal("private or cross-room response was broadcast")
		}
		if kind == "pong" {
			return
		}
	}
}

func assertDegradedRoom(test *testing.T, alice, bob, outsider *websocket.Conn, session, stage string) {
	test.Helper()
	chatSend(test, alice, map[string]any{"type": "chat", "room": "room", "msg_id": stage, "content": "synthetic-" + stage})
	for _, peer := range []*websocket.Conn{alice, bob} {
		if chatRead(test, peer, "chat")["content"] != "synthetic-"+stage {
			test.Fatal("chat failed while AI was unavailable")
		}
	}
	chatSend(test, alice, map[string]any{"type": "wb", "room": "room", "op": "draw", "msg_id": stage})
	chatRead(test, alice, "wb")
	chatRead(test, bob, "wb")
	chatSend(test, alice, map[string]string{"type": "cmd", "room": "room", "to": "room_bob", "action": "set_cohost"})
	if chatRead(test, alice, "cmd_result")["state"] != "applied" {
		test.Fatal("host controls failed during AI outage")
	}
	chatSend(test, bob, map[string]string{"type": "rtc_token", "room": "room", "stream": "room_bob", "request_id": stage})
	if chatRead(test, bob, "rtc_token")["token"] == "" {
		test.Fatal("media admission failed during AI outage")
	}
	chatSend(test, bob, chatHistoryRequest{Type: "chat_history", Room: "room", SessionID: session, RequestID: stage})
	if len(chatRead(test, bob, "chat_history")["messages"].([]any)) == 0 {
		test.Fatal("saved history disappeared during AI outage")
	}
	privateProbe(test, bob, false)
	privateProbe(test, outsider, true)
}

func TestAIServiceFaultMatrixKeepsBusinessUsable(test *testing.T) {
	cases := []struct {
		name   string
		status int
		body   string
		code   string
	}{
		{"plain_503", 503, "private-upstream-canary", "ai_service_unavailable"},
		{"bad_json_200", 200, "private-upstream-canary", "ai_service_invalid_response"},
		{"provider_auth", 502, `{"detail":"agent_llm_auth_failed"}`, "agent_llm_auth_failed"},
		{"upstream_timeout", 504, `{"detail":"agent_timeout"}`, "agent_timeout"},
		{"oversized", 200, strings.Repeat("x", 512*1024+1), "ai_service_unavailable"},
	}
	for _, scenario := range cases {
		test.Run(scenario.name, func(test *testing.T) {
			hub, connect := chatFixture(test)
			hub.rtc = testRTCConfig()
			var recovered atomic.Bool
			backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
				if recovered.Load() {
					_ = json.NewEncoder(writer).Encode(map[string]any{"ok": true, "answer": "controlled recovery fixture", "memory_eligible": false})
					return
				}
				writer.WriteHeader(scenario.status)
				_, _ = writer.Write([]byte(scenario.body))
			}))
			defer backend.Close()
			hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
			alice, bob, outsider := connect("alice"), connect("bob"), connect("outside")
			session := chatJoin(test, alice, "alice", "room")
			chatJoin(test, bob, "bob", "room")
			chatJoin(test, outsider, "outside", "other")
			request := aiRequest{Type: "ai_request", RequestID: "fault", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Message: "synthetic failure question"}
			chatSend(test, alice, request)
			response := chatRead(test, alice, "ai_error")
			if response["code"] != scenario.code {
				test.Fatalf("unexpected safe error classification: %v", response["code"])
			}
			encoded, _ := json.Marshal(response)
			if strings.Contains(string(encoded), "private-upstream-canary") {
				test.Fatal("upstream body leaked")
			}
			waitAIIdle(test, hub)
			assertDegradedRoom(test, alice, bob, outsider, session, "after-fault")
			recovered.Store(true)
			request.RequestID = "manual-retry"
			chatSend(test, alice, request)
			if chatRead(test, alice, "ai_answer")["answer"] != "controlled recovery fixture" {
				test.Fatal("manual retry did not recover")
			}
			waitAIIdle(test, hub)
			assertDegradedRoom(test, alice, bob, outsider, session, "after-recovery")
		})
	}
}

func TestSlowAIRequestDoesNotBlockRoomAndCanBeCanceled(test *testing.T) {
	hub, connect := chatFixture(test)
	hub.rtc = testRTCConfig()
	started, release := make(chan struct{}), make(chan struct{})
	var releaseOnce sync.Once
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		close(started)
		select {
		case <-request.Context().Done():
		case <-release:
		}
	}))
	test.Cleanup(backend.Close)
	test.Cleanup(func() { releaseOnce.Do(func() { close(release) }) })
	hub.ConfigureAI(config.AIConfig{Enabled: true, AssistantURL: backend.URL, InternalKey: strings.Repeat("k", 48)})
	alice, bob, outsider := connect("alice"), connect("bob"), connect("outside")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	chatJoin(test, outsider, "outside", "other")
	chatSend(test, alice, aiRequest{Type: "ai_request", RequestID: "slow", Room: "room", SessionID: session, ThreadID: strings.Repeat("a", 32), Mode: "meeting", Message: "slow fixture"})
	select {
	case <-started:
	case <-time.After(2 * time.Second):
		test.Fatal("controlled request did not start")
	}
	assertDegradedRoom(test, alice, bob, outsider, session, "while-waiting")
	chatSend(test, alice, map[string]string{"type": "agent_revoke"})
	privateProbe(test, alice, false)
	waitAIIdle(test, hub)
}

func TestInternalRequestDeadlineAndRedirectIsolation(test *testing.T) {
	hub := NewHub(nil)
	var redirected atomic.Int32
	target := httptest.NewServer(http.HandlerFunc(func(http.ResponseWriter, *http.Request) { redirected.Add(1) }))
	defer target.Close()
	redirect := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		http.Redirect(writer, request, target.URL, 307)
	}))
	defer redirect.Close()
	if _, status, err := hub.internalPost(context.Background(), redirect.URL, map[string]string{"fixture": "only"}); err != nil || status != 307 || redirected.Load() != 0 {
		test.Fatal("internal credential redirect was followed")
	}
	stalled := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		<-request.Context().Done()
	}))
	defer stalled.Close()
	ctx, cancel := context.WithTimeout(context.Background(), 80*time.Millisecond)
	defer cancel()
	if _, _, err := hub.internalPost(ctx, stalled.URL, map[string]string{"fixture": "only"}); err == nil || ctx.Err() != context.DeadlineExceeded {
		test.Fatal("internal request ignored its deadline")
	}
	offline := httptest.NewServer(http.HandlerFunc(func(http.ResponseWriter, *http.Request) {}))
	offline.Close()
	if _, _, err := hub.internalPost(context.Background(), offline.URL, map[string]string{"fixture": "only"}); err == nil {
		test.Fatal("connection refusal became success")
	}
}

func TestManagedASRFailureReleasesAuthorizationAndAllowsRetry(test *testing.T) {
	hub, _, _, host, guest, _ := recorderFixture(test)
	var recovered atomic.Bool
	backend := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		if !recovered.Load() {
			writer.WriteHeader(503)
			_, _ = writer.Write([]byte("private-recorder-canary"))
			return
		}
		var payload map[string]any
		_ = json.NewDecoder(request.Body).Decode(&payload)
		writer.WriteHeader(202)
		_ = json.NewEncoder(writer).Encode(map[string]any{"run_id": payload["run_id"], "state": "starting"})
	}))
	defer backend.Close()
	hub.ConfigureAI(config.AIConfig{Enabled: true, MeetingURL: backend.URL, WorkerSignalURL: "ws://127.0.0.1:9001", InternalKey: strings.Repeat("k", 48)})
	chatSend(test, host, map[string]string{"type": "recorder_control", "action": "prepare", "request_id": "failed-start"})
	if chatRead(test, host, "recorder_error")["code"] != "server_recorder_unavailable" {
		test.Fatal("ASR failure was not reported safely")
	}
	hub.mu.RLock()
	remaining := len(hub.recorders)
	hub.mu.RUnlock()
	if remaining != 0 {
		test.Fatal("failed recorder retained room authorization")
	}
	chatSend(test, host, map[string]string{"type": "chat", "room": "room1", "msg_id": "during-asr-outage", "content": "retained fixture"})
	chatRead(test, host, "chat")
	chatRead(test, guest, "chat")
	recovered.Store(true)
	chatSend(test, host, map[string]string{"type": "recorder_control", "action": "prepare", "request_id": "retry-start"})
	response := chatRead(test, host, "recorder_result")
	if response["managed"] != true || response["token"] != nil {
		test.Fatal("ASR retry did not retain managed credential boundary")
	}
	chatSend(test, host, map[string]string{"type": "recorder_control", "action": "stop", "request_id": "stop"})
	chatRead(test, host, "recorder_result")
	hub.mu.RLock()
	remaining = len(hub.recorders)
	hub.mu.RUnlock()
	if remaining != 0 {
		test.Fatal("stopped recorder retained authorization")
	}
	privateProbe(test, guest, false)
}

func TestASRWorkerDisconnectKeepsSavedTranscriptReadable(test *testing.T) {
	hub, host, _, hostConnection, guest, anonymous := recorderFixture(test)
	hub.mu.RLock()
	session := host.meeting.ID
	hub.mu.RUnlock()
	hub.transcriptStore = &memoryTranscriptStore{records: map[string][]storage.TranscriptRecord{session: {{ChatRecord: storage.ChatRecord{SessionID: session, Seq: 1, User: "alice", Content: "saved-before-outage"}, Kind: "speech"}}}}
	grant, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		test.Fatal("recorder fixture unavailable")
	}
	worker := anonymous()
	chatSend(test, worker, map[string]any{"type": "recorder_attach", "token": grant["token"]})
	chatRead(test, worker, "recorder_ready")
	_ = worker.Close()
	deadline := time.Now().Add(2 * time.Second)
	for {
		hub.mu.RLock()
		gone := len(hub.recorders) == 0
		hub.mu.RUnlock()
		if gone {
			break
		}
		if time.Now().After(deadline) {
			test.Fatal("disconnected ASR worker retained room")
		}
		time.Sleep(time.Millisecond)
	}
	chatSend(test, guest, chatHistoryRequest{Type: "transcript_history", Room: "room1", SessionID: session, RequestID: "after-worker-loss"})
	history := chatRead(test, guest, "transcript_history")
	records := history["messages"].([]any)
	if len(records) != 1 || records[0].(map[string]any)["content"] != "saved-before-outage" {
		test.Fatal("worker loss removed saved transcripts")
	}
	if _, code = hub.prepareRecorder(host, "prepare"); code != "" {
		test.Fatal("worker loss prevented manual restart")
	}
	_, _ = hub.prepareRecorder(host, "stop")
	privateProbe(test, hostConnection, false)
}

package server

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"

	"github.com/gorilla/websocket"
)

func recorderFixture(test *testing.T) (*Hub, *Client, *Client, *websocket.Conn, *websocket.Conn, func() *websocket.Conn) {
	test.Helper()
	hub, connect := chatFixture(test)
	hub.rtc = testRTCConfig()
	hub.rtc.RecorderEnabled = true
	hub.rtc.AdmissionEnabled, hub.rtc.AdmissionListen, hub.rtc.UpstreamURL = true, "127.0.0.1:7880", "http://127.0.0.1:7885"
	first, second := connect("alice"), connect("bob")
	chatJoin(test, first, "alice", "room1")
	chatJoin(test, second, "bob", "room1")
	hub.mu.RLock()
	host, guest := hub.findClientByRoomStreamLocked("room1", "room1_alice"), hub.findClientByRoomStreamLocked("room1", "room1_bob")
	hub.mu.RUnlock()
	endpoint := httptest.NewServer(http.HandlerFunc(hub.ServeWS))
	test.Cleanup(endpoint.Close)
	test.Cleanup(func() { hub.mu.Lock(); hub.stopRecorderLocked("room1"); hub.mu.Unlock() })
	anonymous := func() *websocket.Conn {
		connection, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(endpoint.URL, "http"), nil)
		if err != nil {
			test.Fatal(err)
		}
		test.Cleanup(func() { _ = connection.Close() })
		return connection
	}
	return hub, host, guest, first, second, anonymous
}

func TestRecorderNeedsHostAndReadOnlyAdmission(t *testing.T) {
	hub, host, guest, _, _, anonymous := recorderFixture(t)
	hub.rtc.RecorderEnabled = false
	if _, code := hub.prepareRecorder(host, "prepare"); code != "recorder_disabled" {
		t.Fatal(code)
	}
	hub.rtc.RecorderEnabled = true
	if _, code := hub.prepareRecorder(guest, "prepare"); code != "forbidden" {
		t.Fatal(code)
	}
	grant, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		t.Fatal(code)
	}
	token := grant["token"].(string)
	claims, valid := hub.parseAdmissionToken(token)
	if !valid || claims.Video.CanPublish || claims.Video.CanPublishData || !claims.Video.CanSubscribe {
		t.Fatal("invalid recorder scope")
	}
	request := httptest.NewRequest("GET", "http://example/rtc", nil)
	if _, _, allowed := hub.admitRTC(request, claims); allowed {
		t.Fatal("unattached grant admitted")
	}
	if _, code := hub.prepareRecorder(host, "prepare"); code != "recorder_busy" {
		t.Fatal(code)
	}
	worker := anonymous()
	chatSend(t, worker, map[string]string{"type": "recorder_attach", "token": token})
	if ready := chatRead(t, worker, "recorder_ready"); len(ready["members"].([]any)) != 2 {
		t.Fatal("missing authenticated source map")
	}
	admitted, cleanup, allowed := hub.admitRTC(request, claims)
	if !allowed {
		t.Fatal("attached worker denied")
	}
	defer cleanup()
	chatSend(t, worker, map[string]string{"type": "auth_register", "user": "forged", "password": "123456"})
	chatSend(t, worker, map[string]string{"type": "ping"})
	for {
		var message map[string]any
		if err := worker.ReadJSON(&message); err != nil {
			t.Fatal(err)
		}
		if message["type"] == "pong" {
			break
		}
		if message["type"] != "recorder_members" {
			t.Fatal("worker reached business authentication")
		}
	}
	if _, code := hub.prepareRecorder(host, "stop"); code != "" {
		t.Fatal(code)
	}
	select {
	case <-admitted.Context().Done():
	default:
		t.Fatal("stop failed to revoke media proxy")
	}
	if _, _, allowed := hub.admitRTC(request, claims); allowed {
		t.Fatal("stopped credential replayed")
	}
}

func TestRecorderSurvivesCreatorLeavingButNotEmptyRoom(t *testing.T) {
	hub, host, _, first, second, anonymous := recorderFixture(t)
	grant, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		t.Fatal(code)
	}
	worker := anonymous()
	chatSend(t, worker, map[string]string{"type": "recorder_attach", "token": grant["token"].(string)})
	chatRead(t, worker, "recorder_ready")
	chatSend(t, first, map[string]string{"type": "leave"})
	chatSend(t, first, map[string]string{"type": "ping"})
	chatRead(t, first, "pong")
	claims, _ := hub.parseAdmissionToken(grant["token"].(string))
	request := httptest.NewRequest("GET", "http://example/rtc", nil)
	_, cleanup, allowed := hub.admitRTC(request, claims)
	if !allowed {
		t.Fatal("creator departure stopped a still-active meeting recorder")
	}
	cleanup()
	chatSend(t, second, map[string]string{"type": "leave"})
	chatSend(t, second, map[string]string{"type": "ping"})
	chatRead(t, second, "pong")
	if _, _, allowed := hub.admitRTC(request, claims); allowed {
		t.Fatal("empty room retained recording access")
	}
}

func TestRecorderRejectsDuplicateAttachAndForgedScope(t *testing.T) {
	hub, host, _, _, _, anonymous := recorderFixture(t)
	grant, _ := hub.prepareRecorder(host, "prepare")
	worker := anonymous()
	chatSend(t, worker, map[string]string{"type": "recorder_attach", "token": grant["token"].(string)})
	chatRead(t, worker, "recorder_ready")
	duplicate := anonymous()
	chatSend(t, duplicate, map[string]string{"type": "recorder_attach", "token": grant["token"].(string)})
	if response := chatRead(t, duplicate, "recorder_error"); response["code"] != "attach_denied" {
		t.Fatal("duplicate worker attached")
	}
	claims, _ := hub.parseAdmissionToken(grant["token"].(string))
	claims.Video.CanPublish = true
	if _, _, allowed := hub.admitRTC(httptest.NewRequest("GET", "http://example/rtc", nil), claims); allowed {
		t.Fatal("publishing grant accepted as a recorder")
	}
}

func TestRecorderCleanupCannotStopReplacementRun(t *testing.T) {
	hub, host, _, _, _, _ := recorderFixture(t)
	first, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		t.Fatal(code)
	}
	if _, code := hub.prepareRecorder(host, "stop"); code != "" {
		t.Fatal(code)
	}
	second, code := hub.prepareRecorder(host, "prepare")
	if code != "" {
		t.Fatal(code)
	}
	if _, code := hub.prepareRecorderRun(host, "stop", first["run_id"].(string)); code != "stale_recorder" {
		t.Fatal(code)
	}
	hub.mu.RLock()
	defer hub.mu.RUnlock()
	if hub.recorders["room1"].id != second["run_id"] {
		t.Fatal("stale cleanup stopped the replacement")
	}
}

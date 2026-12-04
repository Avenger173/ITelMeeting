package server

import (
	"bytes"
	"crypto/sha256"
	"encoding/json"
	"net/http/httptest"
	"strconv"
	"strings"
	"testing"
	"time"
)

func agentCall(hub *Hub, token, path, body string) *httptest.ResponseRecorder {
	method := "POST"
	if path == "/agent/session" {
		method = "GET"
	}
	request := httptest.NewRequest(method, path, bytes.NewBufferString(body))
	request.Header.Set("Authorization", "Bearer "+token)
	response := httptest.NewRecorder()
	hub.ServeAgent(response, request)
	return response
}

func TestQueuedAgentGrantRejectsChangedMembership(test *testing.T) {
	hub, connect := chatFixture(test)
	alice := connect("alice")
	chatJoin(test, alice, "alice", "first")
	hub.mu.RLock()
	client := hub.findClientByRoomStreamLocked("first", "first_alice")
	meeting, generation := client.meeting, client.info.RTCSession
	hub.mu.RUnlock()
	chatJoin(test, alice, "alice", "second")
	if _, code := hub.issueAgentGrantFor(client, meeting, generation); code != "meeting_access_expired" {
		test.Fatal("queued request was authorized for another meeting")
	}
	hub.mu.RLock()
	meeting = client.meeting
	hub.mu.RUnlock()
	if _, code := hub.issueAgentGrantFor(client, meeting, "stale-generation"); code != "meeting_access_expired" {
		test.Fatal("queued request retained a previous join generation")
	}
}

func TestAgentReadScopeAndRevocation(test *testing.T) {
	hub, connect := chatFixture(test)
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room1")
	chatSend(test, alice, chatMessage{Type: "chat", Room: "room1", Content: "明天汇报进度", MsgID: "meeting-fact"})
	chatRead(test, alice, "chat")
	hub.mu.RLock()
	client := hub.findClientByRoomStreamLocked("room1", "room1_alice")
	hub.mu.RUnlock()
	grant, code := hub.issueAgentGrant(client)
	if code != "" {
		test.Fatal(code)
	}
	token := grant["token"].(string)
	response := agentCall(hub, token, "/agent/records", `{"source":"chat","position":"recent","after_seq":0,"limit":10}`)
	if response.Code != 200 || response.Header().Get("Cache-Control") != "no-store" {
		test.Fatal(response.Code)
	}
	var result struct {
		SessionID string           `json:"session_id"`
		Records   []map[string]any `json:"records"`
	}
	if json.Unmarshal(response.Body.Bytes(), &result) != nil || result.SessionID != session || len(result.Records) != 1 || result.Records[0]["id"] != "C1" || result.Records[0]["user"] != "alice" {
		test.Fatal(response.Body.String())
	}
	for _, body := range []string{
		`{"source":"chat","position":"recent","after_seq":0,"limit":21}`,
		`{"source":"chat","position":"recent","after_seq":0,"limit":1,"room":"other"}`,
		`{"source":"users","position":"recent","after_seq":0,"limit":1}`,
		`{"source":"chat","position":"recent","after_seq":0,"limit":1} {}`,
	} {
		if status := agentCall(hub, token, "/agent/records", body).Code; status != 400 {
			test.Fatal(status)
		}
	}
	if agentCall(hub, strings.Repeat("A", 52), "/agent/session", "").Code != 401 {
		test.Fatal("forged grant accepted")
	}
	hub.revokeAgentGrants(client)
	if agentCall(hub, token, "/agent/session", "").Code != 401 {
		test.Fatal("revoked grant accepted")
	}
	grant, _ = hub.issueAgentGrant(client)
	token = grant["token"].(string)
	chatSend(test, alice, map[string]string{"type": "leave"})
	chatSend(test, alice, map[string]string{"type": "ping"})
	chatRead(test, alice, "pong")
	chatJoin(test, alice, "alice", "room1")
	if agentCall(hub, token, "/agent/session", "").Code != 401 {
		test.Fatal("grant survived a new join")
	}
	grant, _ = hub.issueAgentGrant(client)
	token = grant["token"].(string)
	hub.mu.Lock()
	key := sha256.Sum256([]byte(token))
	expired := hub.agentGrants[key]
	expired.expires = time.Now().Add(-time.Second)
	hub.agentGrants[key] = expired
	hub.mu.Unlock()
	if agentCall(hub, token, "/agent/session", "").Code != 401 {
		test.Fatal("expired grant accepted")
	}
}

func TestAgentGrantIsPrivateAndReplacementInvalidatesPrior(test *testing.T) {
	hub, connect := chatFixture(test)
	alice, bob := connect("alice"), connect("bob")
	chatJoin(test, alice, "alice", "room1")
	chatJoin(test, bob, "bob", "room1")
	chatSend(test, alice, map[string]string{"type": "agent_grant", "request_id": "private"})
	first := chatRead(test, alice, "agent_grant")
	chatSend(test, bob, map[string]string{"type": "ping"})
	chatRead(test, bob, "pong")
	chatSend(test, alice, map[string]string{"type": "agent_grant", "request_id": "replace"})
	second := chatRead(test, alice, "agent_grant")
	if agentCall(hub, first["token"].(string), "/agent/session", "").Code != 401 || agentCall(hub, second["token"].(string), "/agent/session", "").Code != 200 {
		test.Fatal("replacement grant failed")
	}
}

func TestSilentLateMemberCanReadEarlierRecordsWithFrozenSnapshot(test *testing.T) {
	hub, connect := chatFixture(test)
	alice := connect("alice")
	chatJoin(test, alice, "alice", "room")
	for index := 1; index <= 25; index++ {
		chatSend(test, alice, chatMessage{Type: "chat", Room: "room", Content: "early meeting fact", MsgID: "fact-" + strconv.Itoa(index)})
		chatRead(test, alice, "chat")
	}
	bob := connect("bob")
	chatJoin(test, bob, "bob", "room")
	hub.mu.RLock()
	client := hub.findClientByRoomStreamLocked("room", "room_bob")
	hub.mu.RUnlock()
	grant, code := hub.issueAgentGrant(client)
	if code != "" {
		test.Fatal(code)
	}
	token := grant["token"].(string)
	var tail map[string]any
	response := agentCall(hub, token, "/agent/records", `{"source":"chat","position":"recent","after_seq":0,"limit":20}`)
	if json.Unmarshal(response.Body.Bytes(), &tail) != nil || response.Code != 200 || tail["has_more"] != false || tail["has_earlier"] != true || tail["through_seq"] != float64(25) {
		test.Fatal(response.Body.String())
	}
	chatSend(test, alice, chatMessage{Type: "chat", Room: "room", Content: "arrived after snapshot", MsgID: "fact-26"})
	chatRead(test, alice, "chat")
	response = agentCall(hub, token, "/agent/records", `{"source":"chat","position":"after","after_seq":0,"limit":20,"through_seq":25}`)
	var earlier struct {
		Through int64            `json:"through_seq"`
		Records []map[string]any `json:"records"`
	}
	if json.Unmarshal(response.Body.Bytes(), &earlier) != nil || response.Code != 200 || earlier.Through != 25 || len(earlier.Records) != 20 || earlier.Records[0]["id"] != "C1" || earlier.Records[0]["user"] != "alice" {
		test.Fatal(response.Body.String())
	}
	for _, body := range []string{
		`{"source":"chat","position":"after","after_seq":0,"limit":20,"through_seq":99}`,
		`{"source":"chat","position":"after","after_seq":26,"limit":20,"through_seq":25}`,
		`{"source":"chat","position":"recent","after_seq":0,"limit":20,"through_seq":-1}`,
	} {
		if agentCall(hub, token, "/agent/records", body).Code != 400 {
			test.Fatal("invalid snapshot accepted")
		}
	}
}

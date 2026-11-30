package server

import (
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/gorilla/websocket"
	"golangsignaling/internal/storage"
)

type memoryChatStore struct {
	mu      sync.Mutex
	records map[string][]storage.ChatRecord
	fail    bool
}

func (store *memoryChatStore) AppendChat(session storage.MeetingSession, user, stream, content, msgID string) (storage.ChatRecord, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return storage.ChatRecord{}, false, errors.New("database unavailable")
	}
	for _, record := range store.records[session.ID] {
		if record.User == user && record.MsgID == msgID {
			if record.Content != content {
				return storage.ChatRecord{}, false, storage.ErrChatConflict
			}
			return record, false, nil
		}
	}
	record := storage.ChatRecord{SessionID: session.ID, Seq: int64(len(store.records[session.ID]) + 1), User: user, Stream: stream, Content: content, MsgID: msgID, TS: time.Now().UnixMilli()}
	store.records[session.ID] = append(store.records[session.ID], record)
	return record, true, nil
}

func (store *memoryChatStore) ReadChat(session string, after int64, through *int64, limit int) (storage.ChatPage, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	page := storage.ChatPage{Messages: []storage.ChatRecord{}, NextSeq: after, ThroughSeq: int64(len(store.records[session]))}
	if store.fail {
		return page, errors.New("database unavailable")
	}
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

func chatFixture(t *testing.T) (*Hub, func(string) *websocket.Conn) {
	t.Helper()
	hub := NewHub(nil)
	hub.chatStore = &memoryChatStore{records: make(map[string][]storage.ChatRecord)}
	endpoint := httptest.NewServer(http.HandlerFunc(func(writer http.ResponseWriter, request *http.Request) {
		connection, err := hub.upgrader.Upgrade(writer, request, nil)
		if err != nil {
			return
		}
		client := &Client{conn: connection, hub: hub, auth: AuthState{Authed: true, User: request.URL.Query().Get("user")}}
		hub.mu.Lock()
		hub.clients[client] = struct{}{}
		hub.mu.Unlock()
		client.readLoopWithHeartbeat(time.Hour, time.Minute)
		hub.onSocketClosed(client)
	}))
	t.Cleanup(endpoint.Close)
	connect := func(user string) *websocket.Conn {
		connection, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(endpoint.URL, "http")+"/?user="+user, nil)
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { _ = connection.Close() })
		return connection
	}
	return hub, connect
}

func chatSend(t *testing.T, connection *websocket.Conn, message any) {
	t.Helper()
	if err := connection.WriteJSON(message); err != nil {
		t.Fatal(err)
	}
}

func chatRead(t *testing.T, connection *websocket.Conn, kind string) map[string]any {
	t.Helper()
	_ = connection.SetReadDeadline(time.Now().Add(5 * time.Second))
	for {
		var message map[string]any
		if err := connection.ReadJSON(&message); err != nil {
			t.Fatal(err)
		}
		if message["type"] == kind {
			return message
		}
		if message["type"] != "members" {
			t.Fatalf("expected %s, received %v", kind, message)
		}
	}
}

func chatJoin(t *testing.T, connection *websocket.Conn, user, room string) string {
	t.Helper()
	chatSend(t, connection, map[string]any{"type": "join", "room": room, "stream": room + "_" + user})
	return chatRead(t, connection, "members")["session_id"].(string)
}

func TestChatPersistencePaginationAndSessionIsolation(t *testing.T) {
	hub, connect := chatFixture(t)
	alice := connect("alice")
	session := chatJoin(t, alice, "alice", "room1")
	for index := 0; index < 3; index++ {
		chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: fmt.Sprint(index), Content: "中文消息🙂"})
		if received := chatRead(t, alice, "chat"); received["seq"] != float64(index+1) || received["user"] != "alice" {
			t.Fatal(received)
		}
	}
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "0", Content: "中文消息🙂"})
	if received := chatRead(t, alice, "chat"); received["seq"] != float64(1) {
		t.Fatal(received)
	}
	bob := connect("bob")
	if joined := chatJoin(t, bob, "bob", "room1"); joined != session {
		t.Fatal("late join created another meeting")
	}
	request := chatHistoryRequest{Type: "chat_history", Room: "room1", SessionID: session, Limit: 2, RequestID: "page1"}
	chatSend(t, bob, request)
	first := chatRead(t, bob, "chat_history")
	if first["through_seq"] != float64(3) || first["next_seq"] != float64(2) || first["has_more"] != true {
		t.Fatal(first)
	}
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "3", Content: "during pagination"})
	chatRead(t, alice, "chat")
	chatRead(t, bob, "chat")
	through := int64(3)
	request.AfterSeq, request.ThroughSeq, request.RequestID = 2, &through, "page2"
	chatSend(t, bob, request)
	second := chatRead(t, bob, "chat_history")
	if second["next_seq"] != float64(3) || second["has_more"] != false || len(second["messages"].([]any)) != 1 {
		t.Fatal(second)
	}
	request.SessionID = "another-session"
	chatSend(t, bob, request)
	if response := chatRead(t, bob, "chat_history_error"); response["code"] != "session_mismatch" {
		t.Fatal(response)
	}
	for _, connection := range []*websocket.Conn{alice, bob} {
		chatSend(t, connection, map[string]string{"type": "leave"})
		chatSend(t, connection, map[string]string{"type": "ping"})
		chatRead(t, connection, "pong")
	}
	newSession := chatJoin(t, bob, "bob", "room1")
	if newSession == session {
		t.Fatal("reused room leaked the old meeting")
	}
	chatSend(t, bob, chatHistoryRequest{Type: "chat_history", Room: "room1", SessionID: newSession, RequestID: "new"})
	if response := chatRead(t, bob, "chat_history"); response["through_seq"] != float64(0) {
		t.Fatal(response)
	}
	hub.chatStore.(*memoryChatStore).mu.Lock()
	defer hub.chatStore.(*memoryChatStore).mu.Unlock()
	if len(hub.chatStore.(*memoryChatStore).records[session]) != 4 {
		t.Fatal("persisted history lost")
	}
}

func TestConcurrentChatHasUniqueCommittedSequences(t *testing.T) {
	_, connect := chatFixture(t)
	alice, bob := connect("alice"), connect("bob")
	chatJoin(t, alice, "alice", "room1")
	chatJoin(t, bob, "bob", "room1")
	errors := make(chan error, 2)
	for _, connection := range []*websocket.Conn{alice, bob} {
		go func(connection *websocket.Conn) {
			for index := 0; index < 20; index++ {
				if err := connection.WriteJSON(chatMessage{Type: "chat", Room: "room1", MsgID: fmt.Sprint(index), Content: "parallel"}); err != nil {
					errors <- err
					return
				}
			}
			errors <- nil
		}(connection)
	}
	for count := 0; count < 2; count++ {
		if err := <-errors; err != nil {
			t.Fatal(err)
		}
	}
	for _, connection := range []*websocket.Conn{alice, bob} {
		seen := make(map[float64]bool)
		for count := 0; count < 40; count++ {
			record := chatRead(t, connection, "chat")
			sequence := record["seq"].(float64)
			if sequence < 1 || sequence > 40 || seen[sequence] {
				t.Fatal(record)
			}
			seen[sequence] = true
		}
	}
}

func TestChatRejectsUnauthenticatedUnjoinedAndKickedUsers(t *testing.T) {
	hub := NewHub(nil)
	client := &Client{}
	hub.clients[client] = struct{}{}
	if _, _, code := hub.chatIdentity(client, "room1", ""); code != "auth_required" {
		t.Fatal(code)
	}
	client.auth = AuthState{Authed: true, User: "alice"}
	if _, _, code := hub.chatIdentity(client, "room1", ""); code != "not_joined" {
		t.Fatal(code)
	}
	client.info = &ClientInfo{Room: "room1", User: "alice", Stream: "room1_alice"}
	client.meeting = &meetingSession{MeetingSession: storage.MeetingSession{ID: "session", Room: "room1"}}
	if _, _, code := hub.chatIdentity(client, "room2", ""); code != "session_mismatch" {
		t.Fatal(code)
	}
	hub.roomKicks["room1"] = map[string]*kickState{"alice": {}}
	if _, _, code := hub.chatIdentity(client, "room1", ""); code != "room_removed" {
		t.Fatal(code)
	}
}

func TestFailedChatNeverBroadcastAndUnicodeNotTruncated(t *testing.T) {
	hub, connect := chatFixture(t)
	alice, bob := connect("alice"), connect("bob")
	chatJoin(t, alice, "alice", "room1")
	chatJoin(t, bob, "bob", "room1")
	store := hub.chatStore.(*memoryChatStore)
	store.mu.Lock()
	store.fail = true
	store.mu.Unlock()
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "fail", Content: "not saved"})
	if response := chatRead(t, alice, "chat_error"); response["code"] != "storage_unavailable" {
		t.Fatal(response)
	}
	chatSend(t, bob, map[string]string{"type": "ping"})
	chatRead(t, bob, "pong")
	store.mu.Lock()
	store.fail = false
	store.mu.Unlock()
	content := strings.Repeat("中", 500)
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "valid", Content: content})
	if response := chatRead(t, alice, "chat"); response["content"] != content {
		t.Fatal("UTF-8 text was truncated")
	}
	chatRead(t, bob, "chat")
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "valid", Content: "different"})
	if response := chatRead(t, alice, "chat_error"); response["code"] != "message_conflict" {
		t.Fatal(response)
	}
	chatSend(t, alice, chatMessage{Type: "chat", Room: "room1", MsgID: "long", Content: content + "中"})
	if response := chatRead(t, alice, "chat_error"); response["code"] != "bad_args" {
		t.Fatal(response)
	}
}

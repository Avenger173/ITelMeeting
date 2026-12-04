package server

import (
	"errors"
	"fmt"
	"sync"
	"testing"

	"golangsignaling/internal/storage"
)

type privateTurnOwner struct {
	session string
	user    string
	turn    storage.PrivateAssistantTurn
}

type memoryPrivateStore struct {
	mu      sync.Mutex
	records []privateTurnOwner
	fail    bool
}

func (store *memoryPrivateStore) SavePrivateAssistant(session storage.MeetingSession, user string, turn storage.PrivateAssistantTurn) (storage.PrivateAssistantTurn, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return turn, errors.New("unavailable")
	}
	for _, record := range store.records {
		if record.session == session.ID && record.user == user && record.turn.TurnID == turn.TurnID {
			if record.turn.Question != turn.Question || record.turn.Answer != turn.Answer || record.turn.ThreadID != turn.ThreadID || record.turn.Provider != turn.Provider || record.turn.Model != turn.Model {
				return turn, storage.ErrPrivateAssistantConflict
			}
			return record.turn, nil
		}
	}
	turn.ID = int64(len(store.records) + 1)
	store.records = append(store.records, privateTurnOwner{session.ID, user, turn})
	return turn, nil
}

func (store *memoryPrivateStore) ReadPrivateAssistant(session, user, thread string, before int64, limit int) (storage.PrivateAssistantPage, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	page := storage.PrivateAssistantPage{ThreadID: thread, Turns: []storage.PrivateAssistantTurn{}}
	if store.fail {
		return page, errors.New("unavailable")
	}
	for index := len(store.records) - 1; index >= 0; index-- {
		record := store.records[index]
		if record.session != session || record.user != user {
			continue
		}
		if page.ThreadID == "" {
			page.ThreadID = record.turn.ThreadID
		}
		if record.turn.ThreadID == page.ThreadID && (before == 0 || record.turn.ID < before) {
			page.Turns = append([]storage.PrivateAssistantTurn{record.turn}, page.Turns...)
		}
	}
	page.HasMore = len(page.Turns) > limit
	if page.HasMore {
		page.Turns = page.Turns[len(page.Turns)-limit:]
	}
	if len(page.Turns) > 0 {
		page.NextBeforeID = page.Turns[0].ID
	}
	return page, nil
}

func TestPrivateAssistantOwnershipRetryAndPagination(test *testing.T) {
	hub, connect := chatFixture(test)
	hub.privateStore = &memoryPrivateStore{}
	alice, bob := connect("alice"), connect("bob")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	thread := fmt.Sprintf("%032x", 1)
	save := map[string]any{"type": "assistant_private_save", "room": "room", "session_id": session, "request_id": "save", "thread_id": thread, "turn_id": fmt.Sprintf("%032x", 1), "question": "private alice question", "answer": "private answer", "actor_user": "bob"}
	chatSend(test, alice, save)
	first := chatRead(test, alice, "assistant_private_saved")
	chatSend(test, alice, save)
	if response := chatRead(test, alice, "assistant_private_saved"); response["id"] != first["id"] {
		test.Fatal("retry duplicated turn")
	}
	save["answer"] = "changed"
	chatSend(test, alice, save)
	if response := chatRead(test, alice, "assistant_private_save_error"); response["code"] != "turn_conflict" {
		test.Fatal(response)
	}
	save["question"] = "bob only"
	chatSend(test, bob, save)
	chatRead(test, bob, "assistant_private_saved")
	for index := 2; index <= 12; index++ {
		save["turn_id"] = fmt.Sprintf("%032x", index)
		save["question"] = fmt.Sprint("alice ", index)
		chatSend(test, alice, save)
		chatRead(test, alice, "assistant_private_saved")
	}
	history := map[string]any{"type": "assistant_private_history", "room": "room", "session_id": session, "request_id": "history", "limit": 10, "user": "alice"}
	chatSend(test, bob, history)
	bobPage := chatRead(test, bob, "assistant_private_history")
	if turns := bobPage["turns"].([]any); len(turns) != 1 || turns[0].(map[string]any)["question"] != "bob only" {
		test.Fatal("owner filter bypassed")
	}
	chatSend(test, alice, history)
	page := chatRead(test, alice, "assistant_private_history")
	if len(page["turns"].([]any)) != 10 || page["has_more"] != true {
		test.Fatal(page)
	}
	history["thread_id"], history["before_id"] = thread, page["next_before_id"]
	chatSend(test, alice, history)
	older := chatRead(test, alice, "assistant_private_history")
	if len(older["turns"].([]any)) != 2 || older["has_more"] != false {
		test.Fatal(older)
	}
	chatSend(test, bob, map[string]string{"type": "ping"})
	chatRead(test, bob, "pong")
	history["session_id"] = "old-session"
	chatSend(test, alice, history)
	if response := chatRead(test, alice, "assistant_private_history_error"); response["code"] != "session_mismatch" {
		test.Fatal(response)
	}
	chatSend(test, alice, map[string]string{"type": "leave"})
	chatSend(test, alice, map[string]string{"type": "ping"})
	chatRead(test, alice, "pong")
	history["session_id"] = session
	chatSend(test, alice, history)
	if response := chatRead(test, alice, "assistant_private_history_error"); response["code"] != "not_joined" {
		test.Fatal(response)
	}
}

func TestPrivateAssistantRejectsInvalidInputAndStorageFailure(test *testing.T) {
	hub, connect := chatFixture(test)
	store := &memoryPrivateStore{fail: true}
	hub.privateStore = store
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room")
	request := map[string]any{"type": "assistant_private_history", "room": "room", "session_id": session, "request_id": "history", "limit": 11}
	chatSend(test, alice, request)
	if response := chatRead(test, alice, "assistant_private_history_error"); response["code"] != "bad_args" {
		test.Fatal(response)
	}
	request["limit"] = 10
	chatSend(test, alice, request)
	if response := chatRead(test, alice, "assistant_private_history_error"); response["code"] != "storage_unavailable" {
		test.Fatal(response)
	}
	request["type"], request["thread_id"], request["turn_id"] = "assistant_private_save", fmt.Sprintf("%032x", 1), fmt.Sprintf("%032x", 2)
	request["question"], request["answer"] = "q", "a"
	chatSend(test, alice, request)
	if response := chatRead(test, alice, "assistant_private_save_error"); response["code"] != "storage_unavailable" {
		test.Fatal(response)
	}
	request["thread_id"] = "invalid"
	chatSend(test, alice, request)
	if response := chatRead(test, alice, "assistant_private_save_error"); response["code"] != "bad_args" {
		test.Fatal(response)
	}
}

package server

import (
	"encoding/json"
	"errors"
	"github.com/gorilla/websocket"
	"golangsignaling/internal/storage"
	"sync"
	"testing"
	"time"
)

type memoryMinutes struct {
	mu       sync.Mutex
	rows     map[string][]storage.MinutesView
	requests map[string]string
	fail     bool
}

func (store *memoryMinutes) ReadMinutes(session string) (storage.MinutesView, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return storage.MinutesView{}, false, errors.New("unavailable")
	}
	rows := store.rows[session]
	if len(rows) == 0 {
		return storage.MinutesView{}, false, nil
	}
	return rows[len(rows)-1], true, nil
}
func (store *memoryMinutes) SaveMinutes(session storage.MeetingSession, update storage.MinutesUpdate) (storage.MinutesView, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return storage.MinutesView{}, false, errors.New("unavailable")
	}
	payload, _ := json.Marshal(update)
	key := session.ID + update.RequestKey
	if previous, found := store.requests[key]; found {
		if previous != string(payload) {
			return storage.MinutesView{}, false, storage.ErrMinutesRequestConflict
		}
		return store.rows[session.ID][update.BaseRevision], true, nil
	}
	if update.BaseRevision != int64(len(store.rows[session.ID])) {
		return storage.MinutesView{}, false, storage.ErrMinutesConflict
	}
	if update.SummaryID != 1 {
		return storage.MinutesView{}, false, storage.ErrMinutesSource
	}
	view := storage.MinutesView{Minutes: storage.MeetingMinutes{Revision: update.BaseRevision + 1, SummaryID: 1, ActorUser: update.ActorUser, TS: time.Now().UnixMilli(), Document: update.Document}, Source: storage.StageSummary{ID: 1}}
	store.rows[session.ID] = append(store.rows[session.ID], view)
	store.requests[key] = string(payload)
	return view, false, nil
}
func minutesRead(test *testing.T, connection *websocket.Conn, expected string) map[string]any {
	test.Helper()
	_ = connection.SetReadDeadline(time.Now().Add(3 * time.Second))
	for {
		var result map[string]any
		if err := connection.ReadJSON(&result); err != nil {
			test.Fatal(err)
		}
		if result["type"] == expected {
			return result
		}
		if result["type"] != "members" && result["type"] != "meeting_minutes_updated" {
			test.Fatalf("unexpected minutes response %v", result["type"])
		}
	}
}
func TestMinutesPermissionsConflictsAndSharing(test *testing.T) {
	hub, connect := chatFixture(test)
	hub.minutesStore = &memoryMinutes{rows: map[string][]storage.MinutesView{}, requests: map[string]string{}}
	alice, bob := connect("alice"), connect("bob")
	session := chatJoin(test, alice, "alice", "room")
	chatJoin(test, bob, "bob", "room")
	query := map[string]any{"type": "meeting_minutes_save", "room": "room", "session_id": session, "request_id": "save-1", "update": storage.MinutesUpdate{SummaryID: 1, Document: storage.MinutesDocument{Title: "Minutes", Progress: "Reviewed progress"}}}
	chatSend(test, bob, query)
	if minutesRead(test, bob, "meeting_minutes_error")["code"] != "minutes_forbidden" {
		test.Fatal("member could write")
	}
	chatSend(test, alice, query)
	response := minutesRead(test, alice, "meeting_minutes_saved")
	if response["record"].(map[string]any)["minutes"].(map[string]any)["actor_user"] != "alice" {
		test.Fatal("wrong author")
	}
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_saved")["cached"] != true {
		test.Fatal("retry not cached")
	}
	late := connect("late")
	chatJoin(test, late, "late", "room")
	chatSend(test, late, map[string]any{"type": "meeting_minutes_read", "room": "room", "session_id": session, "request_id": "read"})
	if minutesRead(test, late, "meeting_minutes")["record"] == nil {
		test.Fatal("late reader missing saved minutes")
	}
	query["request_id"] = "stale-save"
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_error")["code"] != "minutes_conflict" {
		test.Fatal("stale save overwrote")
	}
	hub.mu.Lock()
	hub.roomCoHosts["room"] = map[string]struct{}{"room_bob": {}}
	hub.mu.Unlock()
	query["update"] = storage.MinutesUpdate{BaseRevision: 1, SummaryID: 1, Document: storage.MinutesDocument{Title: "Minutes", Tasks: "Reviewed task"}}
	chatSend(test, bob, query)
	if minutesRead(test, bob, "meeting_minutes_saved")["record"].(map[string]any)["minutes"].(map[string]any)["revision"] != float64(2) {
		test.Fatal("cohost could not save")
	}
	chatSend(test, late, map[string]any{"type": "meeting_minutes_read", "room": "other", "session_id": session, "request_id": "cross"})
	if minutesRead(test, late, "meeting_minutes_error")["code"] != "session_mismatch" {
		test.Fatal("cross room read allowed")
	}
	query["actor_user"] = "forged"
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_error")["code"] != "bad_args" {
		test.Fatal("forged field accepted")
	}
}

func TestMinutesStorageFailureAndUntrustedFields(test *testing.T) {
	hub, connect := chatFixture(test)
	store := &memoryMinutes{rows: map[string][]storage.MinutesView{}, requests: map[string]string{}, fail: true}
	hub.minutesStore = store
	alice := connect("alice")
	session := chatJoin(test, alice, "alice", "room")
	query := map[string]any{"type": "meeting_minutes_read", "room": "room", "session_id": session, "request_id": "unavailable"}
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_error")["code"] != "minutes_storage_unavailable" {
		test.Fatal("read failure hidden")
	}
	query["type"] = "meeting_minutes_save"
	query["update"] = map[string]any{"base_revision": 0, "summary_id": 1, "document": storage.MinutesDocument{Title: "Minutes", Progress: "progress"}}
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_error")["code"] != "minutes_storage_unavailable" {
		test.Fatal("failed save reported success")
	}
	query["update"].(map[string]any)["actor_user"] = "forged"
	chatSend(test, alice, query)
	if minutesRead(test, alice, "meeting_minutes_error")["code"] != "bad_args" {
		test.Fatal("client author accepted")
	}
}

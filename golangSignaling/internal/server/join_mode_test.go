package server

import "testing"

func TestExplicitCreateAndJoinModes(test *testing.T) {
	hub, connect := chatFixture(test)
	alice, bob := connect("alice"), connect("bob")
	chatSend(test, alice, map[string]any{"type": "join", "mode": "create", "room": "123456", "stream": "123456_alice"})
	session := chatRead(test, alice, "members")["session_id"]
	chatSend(test, bob, map[string]any{"type": "join", "mode": "create", "room": "123456", "stream": "123456_bob"})
	if chatRead(test, bob, "join_error")["code"] != "room_exists" {
		test.Fatal("create collision joined existing room")
	}
	chatSend(test, bob, map[string]any{"type": "join", "mode": "join", "room": "654321", "stream": "654321_bob"})
	if chatRead(test, bob, "join_error")["code"] != "room_not_found" {
		test.Fatal("join silently created room")
	}
	hub.mu.RLock()
	_, created := hub.roomMeetings["654321"]
	hub.mu.RUnlock()
	if created {
		test.Fatal("invalid join created state")
	}
	chatSend(test, bob, map[string]any{"type": "join", "mode": "join", "room": "123456", "stream": "123456_bob"})
	if chatRead(test, bob, "members")["session_id"] != session {
		test.Fatal("join changed meeting instance")
	}
}

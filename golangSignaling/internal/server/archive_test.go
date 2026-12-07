package server

import (
	"crypto/sha256"
	"testing"
	"time"
)

func TestLiveGrantDoesNotInvalidateAnotherArchivesJob(test *testing.T) {
	hub, connect := chatFixture(test)
	alice := connect("alice")
	chatJoin(test, alice, "alice", "room")
	reader := &Client{auth: AuthState{Authed: true, User: "reader"}}
	keep := sha256.Sum256([]byte("archive-fixture"))
	expired := sha256.Sum256([]byte("expired-fixture"))
	hub.mu.Lock()
	hub.clients[reader] = struct{}{}
	hub.agentGrants[keep] = agentGrant{client: reader, archived: true, expires: time.Now().Add(time.Minute)}
	hub.agentGrants[expired] = agentGrant{client: reader, archived: true, expires: time.Now().Add(-time.Minute)}
	hub.mu.Unlock()
	hub.mu.RLock()
	var live *Client
	for client := range hub.clients {
		if client.info != nil && client.auth.User == "alice" {
			live = client
		}
	}
	hub.mu.RUnlock()
	if _, code := hub.issueAgentGrant(live); code != "" {
		test.Fatal(code)
	}
	hub.mu.RLock()
	_, kept := hub.agentGrants[keep]
	_, stale := hub.agentGrants[expired]
	hub.mu.RUnlock()
	if !kept || stale {
		test.Fatal("archive grant cleanup broke concurrent job")
	}
}

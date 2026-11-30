package server

import (
	"context"
	"errors"
	"testing"
	"time"
)

type removalFunc func(context.Context, string, string) error

func (f removalFunc) RemoveParticipant(ctx context.Context, room, id string) error {
	return f(ctx, room, id)
}

func kickFixture() (*Hub, *Client, *Client) {
	h := NewHub(nil, testRTCConfig())
	host := &Client{auth: AuthState{Authed: true, User: "alice"}, info: &ClientInfo{Room: "r", User: "alice", Stream: "r_alice"}}
	guest := &Client{auth: AuthState{Authed: true, User: "bob"}, info: &ClientInfo{Room: "r", User: "bob", Stream: "r_bob"}}
	h.clients[host] = struct{}{}
	h.clients[guest] = struct{}{}
	h.roomHostStream["r"] = "r_alice"
	return h, host, guest
}

func TestKickEnforcesRolesAndTargetScope(t *testing.T) {
	h, host, guest := kickFixture()
	calls := 0
	h.rtcAdmin = removalFunc(func(context.Context, string, string) error { calls++; return nil })
	if _, code := h.kickMember(guest, "r", "r_alice"); code != "forbidden" {
		t.Fatal(code)
	}
	peer := &Client{auth: AuthState{Authed: true, User: "carol"}, info: &ClientInfo{Room: "r", User: "carol", Stream: "r_carol"}}
	h.clients[peer] = struct{}{}
	h.roomCoHosts["r"] = map[string]struct{}{"r_bob": {}, "r_carol": {}}
	if _, code := h.kickMember(guest, "r", "r_carol"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := h.kickMember(guest, "r", "r_alice"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := h.kickMember(host, "other", "r_bob"); code != "not_joined" {
		t.Fatal(code)
	}
	if _, code := h.kickMember(host, "r", "r_alice"); code != "self_kick" {
		t.Fatal(code)
	}
	if calls != 0 || guest.info == nil {
		t.Fatal("unauthorized action reached media service")
	}
}

func TestCohostCanRemoveOrdinaryMember(t *testing.T) {
	h, _, cohost := kickFixture()
	h.roomCoHosts["r"] = map[string]struct{}{"r_bob": {}}
	guest := &Client{auth: AuthState{Authed: true, User: "carol"}, info: &ClientInfo{Room: "r", User: "carol", Stream: "r_carol"}}
	h.clients[guest] = struct{}{}
	h.rtcAdmin = removalFunc(func(context.Context, string, string) error { return nil })
	result, code := h.kickMember(cohost, "r", "r_carol")
	if code != "" || result.target != guest || guest.info != nil {
		t.Fatalf("cohost removal failed: %s", code)
	}
}

func TestKickCommitsOnlyAfterMediaConfirmation(t *testing.T) {
	h, host, guest := kickFixture()
	h.rtcAdmin = removalFunc(func(_ context.Context, room, id string) error {
		if room != "r" || id != "r_bob" || guest.info == nil {
			t.Error("wrong target or premature detach")
		}
		return nil
	})
	result, code := h.kickMember(host, "r", "r_bob")
	if code != "" || result.target != guest || guest.info != nil || !guest.closing || !h.memberBlockedLocked("r", "bob") {
		t.Fatalf("kick did not commit: %s", code)
	}
	// The business block ends when this business room empties.
	delete(h.clients, host)
	delete(h.clients, guest)
	h.broadcastMembers("r")
	if h.memberBlockedLocked("r", "bob") {
		t.Fatal("empty room retained a stale business ban")
	}
}

func TestMediaFailureRollsBackPendingBlock(t *testing.T) {
	h, host, guest := kickFixture()
	h.rtcAdmin = removalFunc(func(context.Context, string, string) error { return errors.New("unavailable") })
	if _, code := h.kickMember(host, "r", "r_bob"); code != "rtc_remove_failed" {
		t.Fatal(code)
	}
	if guest.info == nil || guest.closing || h.memberBlockedLocked("r", "bob") {
		t.Fatal("failed removal changed membership")
	}
}

func TestPendingRemovalDoesNotBlockHubOrDeleteNewRoomMembership(t *testing.T) {
	h, host, guest := kickFixture()
	started, finish := make(chan struct{}), make(chan struct{})
	h.rtcAdmin = removalFunc(func(context.Context, string, string) error { close(started); <-finish; return nil })
	done := make(chan kickResult, 1)
	go func() { result, _ := h.kickMember(host, "r", "r_bob"); done <- result }()
	<-started
	checked := make(chan string, 1)
	go func() { _, code := h.rtcIdentity(guest, rtcTokenRequest{}); checked <- code }()
	select {
	case code := <-checked:
		if code != "room_removed" {
			t.Error(code)
		}
	case <-time.After(time.Second):
		close(finish)
		t.Fatal("media request held hub lock")
	}
	h.mu.Lock()
	guest.info = &ClientInfo{Room: "new", User: "bob", Stream: "new_bob"}
	h.mu.Unlock()
	close(finish)
	result := <-done
	if result.target != nil || guest.info.Room != "new" || guest.closing {
		t.Fatal("old kick affected a new room session")
	}
}

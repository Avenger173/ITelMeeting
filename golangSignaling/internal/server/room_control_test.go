package server

import "testing"

func TestRoleTransferAndCohostHierarchy(t *testing.T) {
	hub, host, guest := kickFixture()
	peer := &Client{auth: AuthState{Authed: true, User: "carol"}, info: &ClientInfo{Room: "r", User: "carol", Stream: "r_carol"}}
	hub.clients[peer] = struct{}{}
	if _, code := hub.controlRoom(guest, "r", "r_bob", "set_host"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(host, "r", "r_bob", "set_cohost"); code != "" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(guest, "r", "r_carol", "set_host"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(guest, "r", "r_alice", "stop_share"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(host, "r", "r_carol", "set_host"); code != "" || hub.roomHostStream["r"] != "r_carol" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(host, "r", "r_bob", "unset_cohost"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := hub.controlRoom(peer, "r", "r_bob", "unset_cohost"); code != "" {
		t.Fatal(code)
	}
	if _, present := hub.roomCoHosts["r"]["r_bob"]; present {
		t.Fatal("cohost was not removed")
	}
	if _, code := hub.controlRoom(host, "other", "r_bob", "set_host"); code != "not_joined" {
		t.Fatal(code)
	}
}

func TestHostElectionPrefersLiveCohostDeterministically(t *testing.T) {
	hub := NewHub(nil)
	hub.roomCoHosts["r"] = map[string]struct{}{"z": {}, "y": {}, "gone": {}}
	if next := hub.chooseHostLocked("r", []string{"z", "a", "y"}); next != "y" {
		t.Fatal(next)
	}
	if next := hub.chooseHostLocked("r", []string{"b", "a"}); next != "a" {
		t.Fatal(next)
	}
}

func TestShareStopWaitsForMatchingConfirmation(t *testing.T) {
	hub, host, guest := kickFixture()
	guest.info.Share = true
	result, code := hub.controlRoom(host, "r", "r_bob", "stop_share")
	if code != "" || result.pending == nil || !guest.info.Share {
		t.Fatal("premature success", code)
	}
	if _, code := hub.controlRoom(host, "r", "r_bob", "stop_share"); code != "control_pending" {
		t.Fatal(code)
	}
	stopped := false
	if pending := hub.updateShareLocked(guest, &stopped, "stale"); pending != nil || !guest.info.Share {
		t.Fatal("stale confirmation accepted")
	}
	if pending := hub.updateShareLocked(guest, &stopped, result.pending.id); pending != result.pending || guest.info.Share || hub.shareStops[guest] != nil {
		t.Fatal("confirmation not committed")
	}
}

func TestShareTimeoutAndNewSessionDoNotFabricateStoppedState(t *testing.T) {
	hub, host, guest := kickFixture()
	guest.info.Share = true
	result, _ := hub.controlRoom(host, "r", "r_bob", "stop_share")
	hub.expireShareStop(result.pending, "share_stop_timeout")
	if !guest.info.Share || hub.shareStops[guest] != nil {
		t.Fatal("timeout changed share state")
	}
	stopped := false
	hub.updateShareLocked(guest, &stopped, result.pending.id)
	if guest.info.Share {
		t.Fatal("late confirmation lost actual state")
	}
	sharing := true
	hub.updateShareLocked(guest, &sharing, "")
	hub.updateShareLocked(guest, &stopped, result.pending.id)
	if !guest.info.Share {
		t.Fatal("old response stopped a newly started share")
	}
	result, _ = hub.controlRoom(host, "r", "r_bob", "stop_share")
	hub.mu.Lock()
	hub.removeClientFromRoomLocked(guest)
	guest.info = &ClientInfo{Room: "r", User: "bob", Stream: "r_bob", Share: true}
	hub.mu.Unlock()
	hub.updateShareLocked(guest, &stopped, result.pending.id)
	if !guest.info.Share || hub.shareStops[guest] != nil {
		t.Fatal("old response affected new membership")
	}
}

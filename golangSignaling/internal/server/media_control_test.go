package server

import (
	"context"
	"errors"
	"testing"
	"time"
)

type muteAdmin struct {
	mute func(context.Context, string, string, bool) (int, error)
}

func (admin muteAdmin) RemoveParticipant(context.Context, string, string) error { return nil }
func (admin muteAdmin) MuteTracks(ctx context.Context, room, identity string, video bool) (int, error) {
	return admin.mute(ctx, room, identity, video)
}

func TestMediaControlRolesAndRestoreRequests(t *testing.T) {
	hub, host, guest := kickFixture()
	calls := 0
	hub.rtcAdmin = muteAdmin{mute: func(_ context.Context, room, identity string, video bool) (int, error) {
		calls++
		if room != "r" || identity != "r_bob" || guest.info == nil {
			t.Error("wrong target")
		}
		return 1, nil
	}}
	if _, code := hub.controlMedia(guest, "r", "r_alice", "mute_audio"); code != "forbidden" {
		t.Fatal(code)
	}
	if _, code := hub.controlMedia(host, "other", "r_bob", "mute_video"); code != "not_joined" {
		t.Fatal(code)
	}
	guest.info.Audio, guest.info.Video = true, true
	if _, code := hub.controlMedia(host, "r", "r_bob", "mute_audio"); code != "" || guest.info.Audio || !guest.info.Video {
		t.Fatal(code)
	}
	result, code := hub.controlMedia(host, "r", "r_bob", "unmute_audio")
	if code != "" || !result.requested || guest.info.Audio || calls != 1 {
		t.Fatal("restore optimistically changed state")
	}
	if _, code := hub.controlMedia(host, "r", "r_bob", "mute_video"); code != "" || guest.info.Video {
		t.Fatal(code)
	}
	peer := &Client{auth: AuthState{Authed: true, User: "carol"}, info: &ClientInfo{Room: "r", User: "carol", Stream: "r_carol"}}
	hub.clients[peer] = struct{}{}
	hub.roomCoHosts["r"] = map[string]struct{}{"r_bob": {}, "r_carol": {}}
	for _, target := range []string{"r_alice", "r_carol"} {
		if _, code := hub.controlMedia(guest, "r", target, "mute_video"); code != "forbidden" {
			t.Fatal(code)
		}
	}
}

func TestMuteFailureDoesNotCommitBusinessState(t *testing.T) {
	hub, host, guest := kickFixture()
	guest.info.Audio = true
	hub.rtcAdmin = muteAdmin{mute: func(context.Context, string, string, bool) (int, error) { return 0, errors.New("unavailable") }}
	if _, code := hub.controlMedia(host, "r", "r_bob", "mute_audio"); code != "rtc_mute_failed" || !guest.info.Audio || hub.mediaControls[guest] {
		t.Fatal(code)
	}
}

func TestPendingMuteDoesNotLockHubOrAffectNewSession(t *testing.T) {
	hub, host, guest := kickFixture()
	started, finish := make(chan struct{}), make(chan struct{})
	hub.rtcAdmin = muteAdmin{mute: func(context.Context, string, string, bool) (int, error) { close(started); <-finish; return 1, nil }}
	done := make(chan string, 1)
	go func() { _, code := hub.controlMedia(host, "r", "r_bob", "mute_audio"); done <- code }()
	<-started
	checked := make(chan string, 1)
	go func() { _, code := hub.controlMedia(host, "r", "r_bob", "mute_video"); checked <- code }()
	select {
	case code := <-checked:
		if code != "control_pending" {
			t.Error(code)
		}
	case <-time.After(time.Second):
		close(finish)
		t.Fatal("RPC held global mutex")
	}
	hub.mu.Lock()
	guest.info = &ClientInfo{Room: "new", User: "bob", Stream: "new_bob", Audio: true}
	hub.mu.Unlock()
	close(finish)
	if code := <-done; code != "session_changed" || !guest.info.Audio {
		t.Fatal("old control affected new session")
	}
}

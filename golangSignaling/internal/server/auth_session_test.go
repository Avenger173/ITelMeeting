package server

import (
	"sync"
	"testing"
)

func TestSimultaneousLoginKeepsSingleOwner(t *testing.T) {
	hub := NewHub(nil)
	first, second := &Client{}, &Client{}
	hub.clients[first], hub.clients[second] = struct{}{}, struct{}{}
	start, outcomes := make(chan struct{}), make(chan string, 2)
	var workers sync.WaitGroup
	for _, client := range []*Client{first, second} {
		workers.Add(1)
		go func(client *Client) {
			defer workers.Done()
			<-start
			outcomes <- hub.activateLogin(client, AuthState{Authed: true, User: "alice"})
		}(client)
	}
	close(start)
	workers.Wait()
	close(outcomes)
	counts := map[string]int{}
	for outcome := range outcomes {
		counts[outcome]++
	}
	if counts[""] != 1 || counts["account_in_use"] != 1 {
		t.Fatal(counts)
	}
	owner, rejected := first, second
	if !first.auth.Authed {
		owner, rejected = second, first
	}
	if code := hub.activateLogin(rejected, AuthState{Authed: true, User: "bob"}); code != "" {
		t.Fatal(code)
	}
	if code := hub.activateLogin(owner, AuthState{Authed: true, User: "carol"}); code != "already_authenticated" {
		t.Fatal(code)
	}
	delete(hub.clients, owner)
	replacement := &Client{}
	hub.clients[replacement] = struct{}{}
	if code := hub.activateLogin(replacement, AuthState{Authed: true, User: "alice"}); code != "" {
		t.Fatal(code)
	}
}

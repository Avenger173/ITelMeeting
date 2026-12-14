package server

import (
	"crypto/sha256"
	"errors"
	"github.com/gorilla/websocket"
	"golangsignaling/internal/storage"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"
)

type memoryLogin struct {
	mu      sync.Mutex
	user    storage.User
	digest  [32]byte
	expires int64
	fail    bool
}

func (store *memoryLogin) FindUser(name string) (storage.User, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	return store.user, name == store.user.User, nil
}
func (store *memoryLogin) SaveLogin(user string, digest [32]byte, password string, expires int64) error {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return errors.New("unavailable")
	}
	store.digest = digest
	store.expires = expires
	return nil
}
func (store *memoryLogin) FindLogin(digest [32]byte, now int64) (storage.User, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if store.fail {
		return storage.User{}, false, errors.New("unavailable")
	}
	return store.user, digest == store.digest && store.expires > now, nil
}
func (store *memoryLogin) RefreshLogin(digest [32]byte, now, expires int64) (bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if digest != store.digest || store.expires <= now {
		return false, nil
	}
	store.expires = expires
	return true, nil
}
func (store *memoryLogin) RevokeLogin(digest [32]byte) error {
	store.mu.Lock()
	defer store.mu.Unlock()
	if digest == store.digest {
		store.digest = [32]byte{}
	}
	return nil
}

func loginFixture(test *testing.T, store *memoryLogin) (*Hub, func() *websocket.Conn) {
	test.Helper()
	hub := NewHub(nil)
	hub.loginStore = store
	endpoint := httptest.NewServer(http.HandlerFunc(hub.ServeWS))
	test.Cleanup(endpoint.Close)
	return hub, func() *websocket.Conn {
		connection, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(endpoint.URL, "http"), nil)
		if err != nil {
			test.Fatal(err)
		}
		test.Cleanup(func() { _ = connection.Close() })
		return connection
	}
}

func waitLoginRelease(test *testing.T, hub *Hub) {
	test.Helper()
	until := time.Now().Add(time.Second)
	for time.Now().Before(until) {
		hub.mu.RLock()
		online := 0
		for client := range hub.clients {
			if client.auth.Authed && !client.closing {
				online++
			}
		}
		hub.mu.RUnlock()
		if online == 0 {
			return
		}
		time.Sleep(time.Millisecond)
	}
	test.Fatal("account still online")
}

func TestRememberResumeRestartLogoutAndExpiry(test *testing.T) {
	store := &memoryLogin{user: storage.User{User: "alice", Role: "member", PasswordHash: hashPassword("alice", "fixture-password")}}
	hub, dial := loginFixture(test, store)
	first := dial()
	chatSend(test, first, map[string]any{"type": "auth_login", "user": "alice", "password": "fixture-password", "remember": true})
	response := chatRead(test, first, "auth_ok")
	token, _ := response["resume_token"].(string)
	if !loginTokenPattern.MatchString(token) || store.digest != sha256.Sum256([]byte(token)) {
		test.Fatal("missing opaque hashed session")
	}
	second := dial()
	chatSend(test, second, map[string]any{"type": "auth_resume", "token": token})
	if chatRead(test, second, "auth_fail")["code"] != "account_in_use" {
		test.Fatal("duplicate accepted")
	}
	chatSend(test, second, map[string]any{"type": "auth_login", "user": "alice", "password": "fixture-password", "remember": true})
	if chatRead(test, second, "auth_fail")["code"] != "account_in_use" {
		test.Fatal("password login bypassed online gate")
	}
	store.mu.Lock()
	unchanged := store.digest == sha256.Sum256([]byte(token))
	store.mu.Unlock()
	if !unchanged {
		test.Fatal("rejected login replaced owner credential")
	}
	_ = first.Close()
	waitLoginRelease(test, hub)
	chatSend(test, second, map[string]any{"type": "auth_resume", "token": token})
	chatRead(test, second, "auth_ok")
	_ = second.Close()
	waitLoginRelease(test, hub)
	newHub, newDial := loginFixture(test, store)
	restored := newDial()
	chatSend(test, restored, map[string]any{"type": "auth_resume", "token": token})
	chatRead(test, restored, "auth_ok")
	chatSend(test, restored, map[string]any{"type": "auth_logout"})
	chatRead(test, restored, "auth_logged_out")
	waitLoginRelease(test, newHub)
	rejected := newDial()
	chatSend(test, rejected, map[string]any{"type": "auth_resume", "token": token})
	if chatRead(test, rejected, "auth_fail")["code"] != "invalid_session" {
		test.Fatal("revoked token accepted")
	}
	chatSend(test, rejected, map[string]any{"type": "auth_login", "user": "alice", "password": "fixture-password", "remember": true})
	token = chatRead(test, rejected, "auth_ok")["resume_token"].(string)
	_ = rejected.Close()
	waitLoginRelease(test, newHub)
	store.mu.Lock()
	store.expires = time.Now().Add(-time.Second).UnixMilli()
	store.mu.Unlock()
	expired := newDial()
	chatSend(test, expired, map[string]any{"type": "auth_resume", "token": token})
	if chatRead(test, expired, "auth_fail")["code"] != "invalid_session" {
		test.Fatal("expired token accepted")
	}
}

func TestConcurrentResumeUsesSameSingleOwnerGate(test *testing.T) {
	token := strings.Repeat("A", 52)
	store := &memoryLogin{user: storage.User{User: "alice"}, digest: sha256.Sum256([]byte(token)), expires: time.Now().Add(time.Hour).UnixMilli()}
	_, dial := loginFixture(test, store)
	first, second := dial(), dial()
	var workers sync.WaitGroup
	for _, connection := range []*websocket.Conn{first, second} {
		workers.Add(1)
		go func(peer *websocket.Conn) {
			defer workers.Done()
			_ = peer.WriteJSON(map[string]any{"type": "auth_resume", "token": token})
		}(connection)
	}
	workers.Wait()
	counts := map[string]int{}
	for _, connection := range []*websocket.Conn{first, second} {
		_ = connection.SetReadDeadline(time.Now().Add(time.Second))
		var response map[string]any
		if err := connection.ReadJSON(&response); err != nil {
			test.Fatal(err)
		}
		counts[response["type"].(string)]++
	}
	if counts["auth_ok"] != 1 || counts["auth_fail"] != 1 {
		test.Fatal(counts)
	}
}

func TestResumeFailuresDoNotReserveAccountOrLeakToken(test *testing.T) {
	store := &memoryLogin{user: storage.User{User: "alice", PasswordHash: hashPassword("alice", "fixture-password")}, fail: true}
	hub, dial := loginFixture(test, store)
	connection := dial()
	for _, token := range []string{"bad", strings.Repeat("A", 52)} {
		chatSend(test, connection, map[string]any{"type": "auth_resume", "token": token})
		response := chatRead(test, connection, "auth_fail")
		if strings.Contains(response["msg"].(string), token) {
			test.Fatal("token leaked")
		}
	}
	chatSend(test, connection, map[string]any{"type": "auth_login", "user": "alice", "password": "fixture-password", "remember": true})
	chatRead(test, connection, "auth_fail")
	waitLoginRelease(test, hub)
	store.mu.Lock()
	store.fail = false
	store.mu.Unlock()
	chatSend(test, connection, map[string]any{"type": "auth_login", "user": "alice", "password": "fixture-password", "remember": true})
	chatRead(test, connection, "auth_ok")
}

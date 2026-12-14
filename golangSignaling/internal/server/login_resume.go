package server

import (
	"crypto/rand"
	"crypto/sha256"
	"golangsignaling/internal/storage"
	"regexp"
	"time"
)

type loginRepository interface {
	FindUser(string) (storage.User, bool, error)
	SaveLogin(string, [32]byte, string, int64) error
	FindLogin([32]byte, int64) (storage.User, bool, error)
	RefreshLogin([32]byte, int64, int64) (bool, error)
	RevokeLogin([32]byte) error
}

const loginLifetime = 90 * 24 * time.Hour

var loginTokenPattern = regexp.MustCompile(`^[A-Z2-7]{52}$`)

func (hub *Hub) loginFailure(client *Client, code, message string) {
	_ = client.sendJSON(authFailMessage{Type: "auth_fail", Code: code, Msg: message})
}

func (hub *Hub) handleAuthResume(client *Client, token string) {
	if !loginTokenPattern.MatchString(token) {
		hub.loginFailure(client, "invalid_session", "登录状态已失效，请重新登录")
		return
	}
	if hub.loginStore == nil {
		hub.loginFailure(client, "db_error", "账号服务暂不可用")
		return
	}
	user, found, err := hub.loginStore.FindLogin(sha256.Sum256([]byte(token)), time.Now().UnixMilli())
	if err != nil {
		hub.loginFailure(client, "db_error", "暂时无法恢复登录，请稍后重试")
		return
	}
	if !found {
		hub.loginFailure(client, "invalid_session", "登录状态已失效，请重新登录")
		return
	}
	hub.completeLogin(client, user, false, token)
}

func (hub *Hub) completeLogin(client *Client, user storage.User, remember bool, token string) {
	if code := hub.activateLogin(client, AuthState{Authed: true, User: user.User, Role: user.Role}); code != "" {
		hub.loginFailure(client, code, "该账号已在线，请先退出原客户端后重试登录")
		return
	}
	var err error
	var digest [32]byte
	if remember {
		token = rand.Text() + rand.Text()
		digest = sha256.Sum256([]byte(token))
		err = hub.loginStore.SaveLogin(user.User, digest, user.PasswordHash, time.Now().Add(loginLifetime).UnixMilli())
	} else if token != "" {
		digest = sha256.Sum256([]byte(token))
		var refreshed bool
		refreshed, err = hub.loginStore.RefreshLogin(digest, time.Now().UnixMilli(), time.Now().Add(loginLifetime).UnixMilli())
		if err == nil && !refreshed {
			hub.mu.Lock()
			client.auth = AuthState{}
			hub.mu.Unlock()
			hub.loginFailure(client, "invalid_session", "登录状态已失效，请重新登录")
			return
		}
	}
	if err != nil {
		hub.mu.Lock()
		client.auth = AuthState{}
		hub.mu.Unlock()
		hub.loginFailure(client, "db_error", "登录状态保存失败，请稍后重试")
		return
	}
	hub.mu.Lock()
	client.loginDigest = digest
	hub.mu.Unlock()
	_ = client.sendJSON(authOKMessage{Type: "auth_ok", User: user.User, Role: user.Role, ResumeToken: token})
}

func (hub *Hub) handleAuthLogout(client *Client) {
	hub.mu.RLock()
	digest := client.loginDigest
	hub.mu.RUnlock()
	if digest != ([32]byte{}) && hub.loginStore != nil {
		if err := hub.loginStore.RevokeLogin(digest); err != nil {
			_ = client.sendJSON(map[string]any{"type": "auth_logout_failed"})
			return
		}
	}
	hub.mu.Lock()
	client.closing = true
	hub.mu.Unlock()
	_ = client.sendJSON(map[string]any{"type": "auth_logged_out"})
	_ = client.conn.Close()
}

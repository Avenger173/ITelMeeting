package storage

import (
	"crypto/rand"
	"crypto/sha256"
	"golangsignaling/internal/config"
	"os"
	"testing"
	"time"
)

func TestLoginSessionsMySQL(test *testing.T) {
	if os.Getenv("SMARTMEET_TEST_LOGIN_DB") != "1" {
		test.Skip("explicit isolated MySQL opt-in required")
	}
	settings, err := config.Load()
	if err != nil {
		test.Fatal("test config unavailable")
	}
	store, err := OpenMySQL(settings)
	if err != nil {
		test.Fatal("test database unavailable")
	}
	defer store.Close()
	if err = store.InitSchema(); err != nil {
		test.Fatal("schema is not idempotent")
	}
	user := "login_fixture_" + rand.Text()
	defer func() {
		_, _ = store.db.Exec(`DELETE FROM account_login_sessions WHERE actor_user=?`, user)
		_, _ = store.db.Exec(`DELETE FROM users WHERE user=?`, user)
	}()
	if err = store.RegisterUser(user, "fixture-password-hash", "member"); err != nil {
		test.Fatal(err)
	}
	digest := sha256.Sum256([]byte(rand.Text()))
	now := time.Now().UnixMilli()
	expires := now + 60000
	if err = store.SaveLogin(user, digest, "fixture-password-hash", expires); err != nil {
		test.Fatal(err)
	}
	if row, ok, err := store.FindLogin(digest, now); err != nil || !ok || row.User != user {
		test.Fatal("saved session not usable")
	}
	for iteration := 0; iteration < 2; iteration++ {
		if ok, err := store.RefreshLogin(digest, now, expires); err != nil || !ok {
			test.Fatal("session renewal failed")
		}
	}
	if _, ok, err := store.FindLogin(digest, expires+100); err != nil || ok {
		test.Fatal("expired session accepted")
	}
	if _, err = store.db.Exec(`UPDATE users SET password_hash='changed-fixture-hash' WHERE user=?`, user); err != nil {
		test.Fatal(err)
	}
	if _, ok, err := store.FindLogin(digest, now); err != nil || ok {
		test.Fatal("password change did not revoke saved login")
	}
	next := sha256.Sum256([]byte(rand.Text()))
	if err = store.SaveLogin(user, next, "changed-fixture-hash", expires); err != nil {
		test.Fatal(err)
	}
	if _, ok, err := store.FindLogin(digest, now); err != nil || ok {
		test.Fatal("old credential survived rotation")
	}
	if err = store.RevokeLogin(digest); err != nil {
		test.Fatal(err)
	}
	if _, ok, err := store.FindLogin(next, now); err != nil || !ok {
		test.Fatal("stale logout revoked replacement credential")
	}
	if err = store.RevokeLogin(next); err != nil {
		test.Fatal(err)
	}
	if _, ok, err := store.FindLogin(next, now); err != nil || ok {
		test.Fatal("logout did not revoke session")
	}
}

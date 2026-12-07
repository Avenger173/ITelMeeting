package storage

import (
	"crypto/rand"
	"golangsignaling/internal/config"
	"os"
	"testing"
	"time"
)

func TestProfilesMySQL(test *testing.T) {
	if os.Getenv("SMARTMEET_TEST_SUMMARY_DB") != "1" {
		test.Skip("explicit local MySQL opt-in required")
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
	nonce := rand.Text()
	alice, bob := "profile_fixture_a_"+nonce, "profile_fixture_b_"+nonce
	session := MeetingSession{ID: rand.Text(), Room: "profile_fixture_" + nonce, StartedMS: time.Now().UnixMilli()}
	defer func() {
		_, _ = store.db.Exec(`DELETE FROM meeting_sessions WHERE id=?`, session.ID)
		for _, user := range []string{alice, bob} {
			_, _ = store.db.Exec(`DELETE FROM user_profiles WHERE actor_user=?`, user)
			_, _ = store.db.Exec(`DELETE FROM users WHERE user=?`, user)
		}
	}()
	for _, user := range []string{alice, bob} {
		if err = store.RegisterUser(user, "synthetic-only", "member"); err != nil {
			test.Fatal(err)
		}
	}
	if err = store.UpdateAvatar(bob, "preset:4"); err != nil {
		test.Fatal(err)
	}
	if rows, readErr := store.Profiles(alice, []string{bob}); readErr != nil || len(rows) != 0 {
		test.Fatal("unrelated profile visible")
	}
	for _, user := range []string{alice, bob} {
		if err = store.Attendance(session, user, alice, false); err != nil {
			test.Fatal(err)
		}
	}
	if rows, readErr := store.Profiles(alice, []string{bob}); readErr != nil || len(rows) != 1 || rows[0].Avatar != "preset:4" {
		test.Fatal("shared profile not readable")
	}
	if _, err = store.db.Exec(`UPDATE meeting_participants SET revoked=1 WHERE session_id=? AND actor_user=?`, session.ID, alice); err != nil {
		test.Fatal(err)
	}
	if rows, readErr := store.Profiles(alice, []string{bob}); readErr != nil || len(rows) != 0 {
		test.Fatal("revoked reader retained access")
	}
	reopened, err := OpenMySQL(settings)
	if err != nil {
		test.Fatal(err)
	}
	defer reopened.Close()
	if rows, readErr := reopened.Profiles(bob, []string{bob}); readErr != nil || len(rows) != 1 || rows[0].Avatar != "preset:4" {
		test.Fatal("profile not durable across connection restart")
	}
}

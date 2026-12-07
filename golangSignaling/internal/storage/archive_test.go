package storage

import (
	"crypto/rand"
	"strings"
	"testing"
)

func checkArchivesMySQL(test *testing.T, store *Store, first, second MeetingSession) {
	test.Helper()
	if err := store.Attendance(first, "archive-owner", "archive-owner", false); err != nil {
		test.Fatal("attendance insert failed")
	}
	if err := store.Attendance(first, "silent-member", "archive-owner", false); err != nil {
		test.Fatal("silent attendance failed")
	}
	if err := store.Attendance(first, "", "archive-owner", true); err != nil {
		test.Fatal("meeting close failed")
	}
	if err := store.Attendance(second, "archive-owner", "archive-owner", false); err != nil {
		test.Fatal("next meeting insert failed")
	}
	rows, err := store.Archives("silent-member", 0, 25, "")
	if err != nil || len(rows) != 1 || rows[0].ID != first.ID || rows[0].State != "ended" {
		test.Fatal("silent member or cross session isolation failed")
	}
	if rows, err = store.Archives("uninvited-"+rand.Text(), 0, 25, first.ID); err != nil || len(rows) != 0 {
		test.Fatal("uninvited access allowed")
	}
	if err = store.RevokeArchive(first, "silent-member"); err != nil {
		test.Fatal("revocation failed")
	}
	if rows, err = store.Archives("silent-member", 0, 25, first.ID); err != nil || len(rows) != 0 {
		test.Fatal("revoked member still has access")
	}
	rows, err = store.Archives("archive-owner", 0, 1, "")
	if err != nil || len(rows) != 1 {
		test.Fatal("archive page failed")
	}
	next, err := store.Archives("archive-owner", rows[0].Started, 1, "", rows[0].ID)
	if err != nil || len(next) != 1 || next[0].ID == rows[0].ID {
		test.Fatal("equal timestamp paging skipped meeting")
	}
	for _, marker := range []string{"a", "b"} {
		if _, err := store.SavePrivateAssistant(first, "archive-owner", PrivateAssistantTurn{ThreadID: strings.Repeat(marker, 32), TurnID: strings.Repeat(marker, 32), Question: "synthetic private question", Answer: "private reply", Provider: "fixture", Model: "fixture"}); err != nil {
			test.Fatal("private fixture failed")
		}
	}
	private, err := store.ArchivePrivate(first.ID, "archive-owner", 0)
	if err != nil || len(private.Turns) != 2 || private.Turns[0].ThreadID == private.Turns[1].ThreadID {
		test.Fatal("archive hid earlier private conversations")
	}
	private, err = store.ArchivePrivate(first.ID, "uninvited", 0)
	if err != nil || len(private.Turns) != 0 {
		test.Fatal("private archive crossed account")
	}
}

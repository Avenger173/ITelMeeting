package storage

import (
	"errors"
	"strings"
	"sync"
	"testing"
)

func TestMinutesDocumentLimits(test *testing.T) {
	document := MinutesDocument{Title: "Minutes", Progress: "Public progress"}
	if !document.Valid() {
		test.Fatal("valid document rejected")
	}
	for _, bad := range []MinutesDocument{{Title: "Minutes"}, {Title: " ", Progress: "x"}, {Title: strings.Repeat("界", 121), Tasks: "x"}, {Title: "Minutes", Tasks: strings.Repeat("界", 4001)}, {Title: "Minutes", Tasks: "x\x00"}} {
		if bad.Valid() {
			test.Fatal("invalid document accepted")
		}
	}
}

func checkMinutesMySQL(test *testing.T, store *Store, session, other MeetingSession, summaryID int64) {
	test.Helper()
	if _, found, err := store.ReadMinutes(session.ID); err != nil || found {
		test.Fatal("new session already has minutes")
	}
	update := MinutesUpdate{SummaryID: summaryID, RequestKey: strings.Repeat("4", 64), ActorUser: "summary_fixture", Document: MinutesDocument{Title: "Synthetic minutes", Progress: "Manually reviewed progress", Tasks: "Owner and deadline not yet agreed"}}
	saved, cached, err := store.SaveMinutes(session, update)
	if err != nil || cached || saved.Minutes.Revision != 1 || saved.Source.ID != summaryID {
		test.Fatal("minutes save failed")
	}
	again, cached, err := store.SaveMinutes(session, update)
	if err != nil || !cached || again.Minutes.Revision != 1 {
		test.Fatal("minutes retry not idempotent")
	}
	changed := update
	changed.Document.Tasks = "different document"
	if _, _, err := store.SaveMinutes(session, changed); !errors.Is(err, ErrMinutesRequestConflict) {
		test.Fatal("same request changed contents")
	}
	if _, _, err := store.SaveMinutes(other, update); !errors.Is(err, ErrMinutesSource) {
		test.Fatal("cross session source accepted")
	}
	if _, found, err := store.ReadMinutes(other.ID); err != nil || found {
		test.Fatal("minutes leaked across sessions")
	}
	update.BaseRevision = 1
	var group sync.WaitGroup
	results := make(chan error, 2)
	for _, marker := range []string{"5", "6"} {
		attempt := update
		attempt.RequestKey = strings.Repeat(marker, 64)
		group.Add(1)
		go func() { defer group.Done(); _, _, err := store.SaveMinutes(session, attempt); results <- err }()
	}
	group.Wait()
	close(results)
	succeeded, conflicted := 0, 0
	for err := range results {
		if err == nil {
			succeeded++
		} else if errors.Is(err, ErrMinutesConflict) {
			conflicted++
		} else {
			test.Fatal("unexpected concurrent save failure")
		}
	}
	if succeeded != 1 || conflicted != 1 {
		test.Fatal("concurrent editors overwrote each other")
	}
	latest, found, err := store.ReadMinutes(session.ID)
	if err != nil || !found || latest.Minutes.Revision != 2 {
		test.Fatal("latest revision not readable")
	}
}

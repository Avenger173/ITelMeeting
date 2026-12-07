package storage

import (
	"context"
	"crypto/rand"
	"errors"
	"os"
	"strings"
	"testing"
	"time"

	"golangsignaling/internal/config"
)

func TestSummaryMySQL(test *testing.T) {
	if os.Getenv("SMARTMEET_TEST_SUMMARY_DB") != "1" {
		test.Skip("Explicit local MySQL integration opt-in required")
	}
	if os.Getenv("SMARTMEET_GO_SIGNAL_CONFIG") == "" {
		test.Fatal("A private test configuration path is required")
	}
	settings, err := config.Load()
	if err != nil {
		test.Fatal("test database configuration unavailable")
	}
	store, err := OpenMySQL(settings)
	if err != nil {
		test.Fatal("test database unavailable")
	}
	defer store.Close()
	sessions := []MeetingSession{{ID: rand.Text(), Room: "summary_db_fixture_" + rand.Text(), StartedMS: time.Now().UnixMilli()}, {ID: rand.Text(), Room: "summary_db_fixture_" + rand.Text(), StartedMS: time.Now().UnixMilli()}}
	defer func() {
		for _, session := range sessions {
			ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
			for _, table := range []string{"meeting_minutes", "meeting_summaries", "meeting_private_assistant_turns", "meeting_transcripts", "meeting_chat_messages"} {
				if _, err := store.db.ExecContext(ctx, `DELETE FROM `+table+` WHERE session_id=?`, session.ID); err != nil {
					test.Error("synthetic row cleanup failed")
				}
			}
			if _, err := store.db.ExecContext(ctx, `DELETE FROM meeting_sessions WHERE id=? AND room=?`, session.ID, session.Room); err != nil {
				test.Error("synthetic session cleanup failed")
			}
			cancel()
		}
	}()
	for _, session := range sessions {
		if _, _, err := store.AppendChat(session, "summary_fixture", session.Room+"_summary_fixture", strings.Repeat("x", 850), "public-fact"); err != nil {
			test.Fatal("synthetic chat insert failed")
		}
	}
	session := sessions[0]
	_, _, err = store.AppendTranscript(session, TranscriptRecord{ChatRecord: ChatRecord{User: "summary_fixture", Stream: session.Room + "_summary_fixture", MsgID: strings.Repeat("a", 32), Content: "capture gap"}, RunID: rand.Text(), Generation: strings.Repeat("b", 32), TrackID: "fixture", Kind: "gap", Reason: "receive_stall", StartMS: time.Now().UnixMilli()})
	if err != nil {
		test.Fatal("synthetic gap insert failed")
	}
	entry := StageSummary{RequestKey: strings.Repeat("1", 64), ActorUser: "summary_fixture", Provider: "fixture", Model: "fixture", SummaryContent: SummaryContent{
		Summary:  SummaryBody{Topics: []SummaryPoint{{Text: "synthetic topic", Refs: []string{"C1"}}}, Progress: []SummaryPoint{}, Decisions: []SummaryPoint{}, OpenQuestions: []SummaryPoint{}},
		Coverage: []SummaryCoverage{{Source: "chat", ThroughSeq: 1, ReadRecords: 1, Complete: true, TruncatedRecords: 1}, {Source: "transcript", ThroughSeq: 1, ReadRecords: 1, Complete: true, TextComplete: true, GapRecords: 1}},
		Sources:  []SummarySource{{ID: "C1", Text: "untrusted source payload must not be saved"}},
	}}
	saved, err := store.SaveSummary(session, entry)
	if err != nil {
		test.Fatal("summary insert failed")
	}
	if saved.ID < 1 || len(saved.Sources) != 1 || saved.Sources[0].Text != strings.Repeat("x", 800) || !saved.Sources[0].Truncated {
		test.Fatal("source evidence was not reconstructed from the database")
	}
	entry.Summary.Topics[0].Text = "changed draft"
	retried, err := store.SaveSummary(session, entry)
	if err != nil || retried.ID != saved.ID || retried.Summary.Topics[0].Text != "synthetic topic" {
		test.Fatal("request retry changed the saved summary")
	}
	if _, exists, err := store.FindSummary(sessions[1].ID, entry.RequestKey); err != nil || exists {
		test.Fatal("summary crossed session boundaries")
	}
	for _, identity := range []string{"T1", "C999", "P1"} {
		entry.RequestKey = strings.Repeat("2", 63) + identity[:1]
		entry.Summary.Topics[0].Refs = []string{identity}
		if _, err := store.SaveSummary(session, entry); !errors.Is(err, ErrSummaryEvidence) {
			test.Fatal("invalid or gap source was accepted")
		}
	}
	entry.RequestKey = strings.Repeat("3", 64)
	entry.Summary.Topics[0].Refs = []string{"C1"}
	entry.Coverage[0].ThroughSeq = 999
	if _, err := store.SaveSummary(session, entry); !errors.Is(err, ErrSummaryEvidence) {
		test.Fatal("future snapshot was accepted")
	}
	page, err := store.ReadSummaries(session.ID, 5)
	if err != nil || len(page) != 1 || page[0].ID != saved.ID {
		test.Fatal("summary history or failed-write isolation failed")
	}
	checkMinutesMySQL(test, store, session, sessions[1], saved.ID)
	checkArchivesMySQL(test, store, session, sessions[1])
}

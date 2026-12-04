package storage

import (
	"context"
	"crypto/sha256"
	"database/sql"
	_ "embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"strings"
	"time"
	"unicode/utf8"
)

//go:embed migrations/005_meeting_minutes.sql
var minutesSchema string

var ErrMinutesConflict = errors.New("minutes revision conflict")
var ErrMinutesRequestConflict = errors.New("minutes request conflict")
var ErrMinutesSource = errors.New("minutes source unavailable")

type MinutesDocument struct {
	Title         string `json:"title"`
	Progress      string `json:"progress"`
	Problems      string `json:"problems"`
	Decisions     string `json:"decisions"`
	Tasks         string `json:"tasks"`
	OpenQuestions string `json:"open_questions"`
}

func (document MinutesDocument) Valid() bool {
	if !utf8.ValidString(document.Title) || strings.TrimSpace(document.Title) == "" || utf8.RuneCountInString(document.Title) > 120 {
		return false
	}
	populated := false
	for _, section := range []string{document.Progress, document.Problems, document.Decisions, document.Tasks, document.OpenQuestions} {
		if !utf8.ValidString(section) || utf8.RuneCountInString(section) > 4000 || strings.ContainsRune(section, '\x00') {
			return false
		}
		populated = populated || strings.TrimSpace(section) != ""
	}
	return populated && !strings.ContainsRune(document.Title, '\x00')
}

type MeetingMinutes struct {
	Revision  int64           `json:"revision"`
	SummaryID int64           `json:"summary_id"`
	ActorUser string          `json:"actor_user"`
	TS        int64           `json:"ts"`
	Document  MinutesDocument `json:"document"`
}

type MinutesUpdate struct {
	BaseRevision int64           `json:"base_revision"`
	SummaryID    int64           `json:"summary_id"`
	Document     MinutesDocument `json:"document"`
	RequestKey   string          `json:"-"`
	ActorUser    string          `json:"-"`
}

type MinutesView struct {
	Minutes MeetingMinutes `json:"minutes"`
	Source  StageSummary   `json:"source"`
}

func (store *Store) initMinutesSchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, minutesSchema)
	return err
}

func scanMinutes(scanner interface{ Scan(...any) error }) (MeetingMinutes, string, error) {
	var record MeetingMinutes
	var digest string
	var raw []byte
	err := scanner.Scan(&record.Revision, &record.SummaryID, &record.ActorUser, &record.TS, &digest, &raw)
	if err == nil {
		err = json.Unmarshal(raw, &record.Document)
	}
	return record, digest, err
}

const minutesColumns = "revision,summary_id,actor_user,ts_ms,payload_hash,document_json"

func (store *Store) ReadMinutes(session string) (MinutesView, bool, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	record, _, err := scanMinutes(store.db.QueryRowContext(ctx, `SELECT `+minutesColumns+` FROM meeting_minutes WHERE session_id=? ORDER BY revision DESC LIMIT 1`, session))
	if errors.Is(err, sql.ErrNoRows) {
		return MinutesView{}, false, nil
	}
	if err != nil {
		return MinutesView{}, false, err
	}
	source, err := scanSummary(store.db.QueryRowContext(ctx, `SELECT `+summaryColumns+` FROM meeting_summaries WHERE session_id=? AND id=?`, session, record.SummaryID))
	return MinutesView{Minutes: record, Source: source}, err == nil, err
}

func (store *Store) SaveMinutes(session MeetingSession, update MinutesUpdate) (MinutesView, bool, error) {
	if !update.Document.Valid() || update.BaseRevision < 0 || update.BaseRevision >= 9007199254740991 || update.SummaryID < 1 || len(update.RequestKey) != 64 || update.ActorUser == "" {
		return MinutesView{}, false, errors.New("invalid minutes update")
	}
	raw, err := json.Marshal(update.Document)
	if err != nil {
		return MinutesView{}, false, err
	}
	payload, _ := json.Marshal(struct {
		Base     int64
		Source   int64
		Document MinutesDocument
	}{update.BaseRevision, update.SummaryID, update.Document})
	digest := sha256.Sum256(payload)
	hash := hex.EncodeToString(digest[:])
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return MinutesView{}, false, err
	}
	defer transaction.Rollback()
	var locked string
	if err = transaction.QueryRowContext(ctx, `SELECT id FROM meeting_sessions WHERE id=? FOR UPDATE`, session.ID).Scan(&locked); err != nil {
		return MinutesView{}, false, err
	}
	record, previousHash, err := scanMinutes(transaction.QueryRowContext(ctx, `SELECT `+minutesColumns+` FROM meeting_minutes WHERE session_id=? AND request_key=?`, session.ID, update.RequestKey))
	cached := err == nil
	if cached && (previousHash != hash || record.ActorUser != update.ActorUser) {
		return MinutesView{}, false, ErrMinutesRequestConflict
	}
	if !cached && !errors.Is(err, sql.ErrNoRows) {
		return MinutesView{}, false, err
	}
	source, err := scanSummary(transaction.QueryRowContext(ctx, `SELECT `+summaryColumns+` FROM meeting_summaries WHERE session_id=? AND id=?`, session.ID, update.SummaryID))
	if errors.Is(err, sql.ErrNoRows) {
		return MinutesView{}, false, ErrMinutesSource
	}
	if err != nil {
		return MinutesView{}, false, err
	}
	if cached {
		return MinutesView{Minutes: record, Source: source}, true, nil
	}
	var latest int64
	if err = transaction.QueryRowContext(ctx, `SELECT COALESCE(MAX(revision),0) FROM meeting_minutes WHERE session_id=?`, session.ID).Scan(&latest); err != nil {
		return MinutesView{}, false, err
	}
	if latest != update.BaseRevision {
		return MinutesView{}, false, ErrMinutesConflict
	}
	record = MeetingMinutes{Revision: latest + 1, SummaryID: source.ID, ActorUser: update.ActorUser, TS: time.Now().UnixMilli(), Document: update.Document}
	_, err = transaction.ExecContext(ctx, `INSERT INTO meeting_minutes(session_id,revision,request_key,payload_hash,summary_id,actor_user,ts_ms,document_json) VALUES(?,?,?,?,?,?,?,?)`, session.ID, record.Revision, update.RequestKey, hash, record.SummaryID, record.ActorUser, record.TS, raw)
	if err != nil {
		return MinutesView{}, false, err
	}
	return MinutesView{Minutes: record, Source: source}, false, transaction.Commit()
}

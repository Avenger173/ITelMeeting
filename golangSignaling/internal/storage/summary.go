package storage

import (
	"context"
	"database/sql"
	_ "embed"
	"encoding/json"
	"errors"
	"strconv"
	"strings"
	"time"
)

//go:embed migrations/004_meeting_summaries.sql
var summarySchema string

var ErrSummaryEvidence = errors.New("summary evidence unavailable")

type SummaryPoint struct {
	Text string   `json:"text"`
	Refs []string `json:"refs"`
}

type SummaryBody struct {
	Topics        []SummaryPoint `json:"topics"`
	Progress      []SummaryPoint `json:"progress"`
	Decisions     []SummaryPoint `json:"decisions"`
	OpenQuestions []SummaryPoint `json:"open_questions"`
}

func (body SummaryBody) Groups() [][]SummaryPoint {
	return [][]SummaryPoint{body.Topics, body.Progress, body.Decisions, body.OpenQuestions}
}

type SummaryCoverage struct {
	Source           string `json:"source"`
	ThroughSeq       int64  `json:"through_seq"`
	ReadRecords      int64  `json:"read_records"`
	MissingRecords   int64  `json:"missing_records"`
	Complete         bool   `json:"complete"`
	TextComplete     bool   `json:"text_complete"`
	TruncatedRecords int64  `json:"truncated_records"`
	GapRecords       int64  `json:"gap_records"`
}

type SummarySource struct {
	ID        string `json:"id"`
	User      string `json:"user"`
	Kind      string `json:"kind"`
	Text      string `json:"text"`
	TimeMS    int64  `json:"time_ms"`
	Truncated bool   `json:"truncated"`
}

type SummaryContent struct {
	Summary  SummaryBody       `json:"summary"`
	Coverage []SummaryCoverage `json:"coverage"`
	Sources  []SummarySource   `json:"sources"`
}

type StageSummary struct {
	ID         int64  `json:"id"`
	RequestKey string `json:"-"`
	ActorUser  string `json:"actor_user"`
	TS         int64  `json:"ts"`
	Provider   string `json:"provider"`
	Model      string `json:"model"`
	SummaryContent
}

const summaryColumns = "id,request_key,actor_user,ts_ms,provider,model,content_json"

func scanSummary(scanner interface{ Scan(...any) error }) (StageSummary, error) {
	var summary StageSummary
	var raw []byte
	err := scanner.Scan(&summary.ID, &summary.RequestKey, &summary.ActorUser, &summary.TS, &summary.Provider, &summary.Model, &raw)
	if err == nil {
		err = json.Unmarshal(raw, &summary.SummaryContent)
	}
	return summary, err
}

func (store *Store) initSummarySchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, summarySchema)
	return err
}

func (store *Store) FindSummary(session, key string) (StageSummary, bool, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	record, err := scanSummary(store.db.QueryRowContext(ctx, `SELECT `+summaryColumns+` FROM meeting_summaries WHERE session_id=? AND request_key=?`, session, key))
	if errors.Is(err, sql.ErrNoRows) {
		return StageSummary{}, false, nil
	}
	return record, err == nil, err
}

func (store *Store) ReadSummaries(session string, limit int) ([]StageSummary, error) {
	if limit < 1 || limit > 5 {
		return nil, errors.New("invalid summary limit")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	rows, err := store.db.QueryContext(ctx, `SELECT `+summaryColumns+` FROM meeting_summaries WHERE session_id=? ORDER BY id DESC LIMIT ?`, session, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	records := []StageSummary{}
	for rows.Next() {
		record, err := scanSummary(rows)
		if err != nil {
			return nil, err
		}
		records = append(records, record)
	}
	return records, rows.Err()
}

func (store *Store) SaveSummary(session MeetingSession, record StageSummary) (StageSummary, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return record, err
	}
	defer transaction.Rollback()
	var locked string
	if err = transaction.QueryRowContext(ctx, `SELECT id FROM meeting_sessions WHERE id=? FOR UPDATE`, session.ID).Scan(&locked); err != nil {
		return record, err
	}
	existing, err := scanSummary(transaction.QueryRowContext(ctx, `SELECT `+summaryColumns+` FROM meeting_summaries WHERE session_id=? AND request_key=?`, session.ID, record.RequestKey))
	if err == nil {
		return existing, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return record, err
	}
	references := map[string][]int64{"chat": {}, "transcript": {}}
	seen := map[string]bool{}
	for _, group := range record.Summary.Groups() {
		for _, point := range group {
			for _, identity := range point.Refs {
				if seen[identity] {
					continue
				}
				seen[identity] = true
				if len(identity) < 2 {
					return record, ErrSummaryEvidence
				}
				sequence, parseErr := strconv.ParseInt(identity[1:], 10, 64)
				if parseErr != nil || sequence < 1 || strconv.FormatInt(sequence, 10) != identity[1:] {
					return record, ErrSummaryEvidence
				}
				source := "chat"
				if identity[0] == 'T' {
					source = "transcript"
				} else if identity[0] != 'C' {
					return record, ErrSummaryEvidence
				}
				references[source] = append(references[source], sequence)
			}
		}
	}
	if len(seen) < 1 || len(seen) > 20 {
		return record, ErrSummaryEvidence
	}
	record.Sources = []SummarySource{}
	for _, coverage := range record.Coverage {
		statement, prefix := `SELECT seq,actor_user,content,ts_ms FROM meeting_chat_messages WHERE session_id=? AND seq IN (`, "C"
		highSQL := `SELECT last_seq FROM meeting_sessions WHERE id=?`
		if coverage.Source == "transcript" {
			statement, prefix = `SELECT seq,actor_user,content,start_ms FROM meeting_transcripts WHERE kind='speech' AND session_id=? AND seq IN (`, "T"
			highSQL = `SELECT COALESCE(MAX(seq),0) FROM meeting_transcripts WHERE session_id=?`
		}
		var highWater int64
		if err = transaction.QueryRowContext(ctx, highSQL, session.ID).Scan(&highWater); err != nil {
			return record, err
		}
		if coverage.ThroughSeq > highWater {
			return record, ErrSummaryEvidence
		}
		sequences := references[coverage.Source]
		if len(sequences) == 0 {
			continue
		}
		arguments := []any{session.ID}
		for _, sequence := range sequences {
			if sequence > coverage.ThroughSeq {
				return record, ErrSummaryEvidence
			}
			arguments = append(arguments, sequence)
		}
		rows, readErr := transaction.QueryContext(ctx, statement+strings.TrimSuffix(strings.Repeat("?,", len(sequences)), ",")+`) ORDER BY seq`, arguments...)
		if readErr != nil {
			return record, readErr
		}
		for rows.Next() {
			var sequence int64
			var source SummarySource
			if err = rows.Scan(&sequence, &source.User, &source.Text, &source.TimeMS); err != nil {
				rows.Close()
				return record, err
			}
			if strings.TrimSpace(source.Text) == "" {
				rows.Close()
				return record, ErrSummaryEvidence
			}
			source.ID, source.Kind = prefix+strconv.FormatInt(sequence, 10), "chat"
			if prefix == "T" {
				source.Kind = "speech"
			}
			characters := []rune(source.Text)
			source.Truncated = len(characters) > 800
			if source.Truncated {
				source.Text = string(characters[:800])
			}
			record.Sources = append(record.Sources, source)
		}
		readErr = rows.Err()
		rows.Close()
		if readErr != nil {
			return record, readErr
		}
	}
	if len(record.Sources) != len(seen) {
		return record, ErrSummaryEvidence
	}
	raw, err := json.Marshal(record.SummaryContent)
	if err != nil {
		return record, err
	}
	record.TS = time.Now().UnixMilli()
	result, err := transaction.ExecContext(ctx, `INSERT INTO meeting_summaries(session_id,request_key,actor_user,ts_ms,provider,model,content_json) VALUES(?,?,?,?,?,?,?)`, session.ID, record.RequestKey, record.ActorUser, record.TS, record.Provider, record.Model, raw)
	if err != nil {
		return record, err
	}
	if record.ID, err = result.LastInsertId(); err != nil {
		return record, err
	}
	return record, transaction.Commit()
}

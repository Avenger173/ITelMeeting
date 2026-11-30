package storage

import (
	"context"
	"database/sql"
	_ "embed"
	"errors"
	"time"
)

//go:embed migrations/002_meeting_transcripts.sql
var transcriptSchema string

var ErrTranscriptConflict = errors.New("transcript identifier conflict")

type TranscriptRecord struct {
	ChatRecord
	RunID          string `json:"run_id"`
	Generation     string `json:"-"`
	TrackID        string `json:"track_id"`
	Kind           string `json:"kind"`
	Reason         string `json:"reason"`
	StartMS        int64  `json:"start_ms"`
	DurationMS     int64  `json:"duration_ms"`
	TimestampBasis string `json:"timestamp_basis"`
}

type TranscriptPage struct {
	Messages   []TranscriptRecord `json:"messages"`
	NextSeq    int64              `json:"next_seq"`
	ThroughSeq int64              `json:"through_seq"`
	HasMore    bool               `json:"has_more"`
}

const transcriptColumns = "seq,run_id,msg_id,actor_user,actor_stream,generation,track_id,kind,content,reason,start_ms,duration_ms,ts_ms"

func scanTranscript(scanner interface{ Scan(...any) error }, session string) (TranscriptRecord, error) {
	record := TranscriptRecord{ChatRecord: ChatRecord{SessionID: session}, TimestampBasis: "received_audio"}
	err := scanner.Scan(&record.Seq, &record.RunID, &record.MsgID, &record.User, &record.Stream, &record.Generation, &record.TrackID, &record.Kind, &record.Content, &record.Reason, &record.StartMS, &record.DurationMS, &record.TS)
	return record, err
}

func (store *Store) initTranscriptSchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, transcriptSchema)
	return err
}

func (store *Store) AppendTranscript(session MeetingSession, record TranscriptRecord) (TranscriptRecord, bool, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return record, false, err
	}
	defer transaction.Rollback()
	if _, err = transaction.ExecContext(ctx, `INSERT INTO meeting_sessions(id,room,started_ms) VALUES(?,?,?) ON DUPLICATE KEY UPDATE id=id`, session.ID, session.Room, session.StartedMS); err != nil {
		return record, false, err
	}
	var lockedID string
	if err = transaction.QueryRowContext(ctx, `SELECT id FROM meeting_sessions WHERE id=? FOR UPDATE`, session.ID).Scan(&lockedID); err != nil {
		return record, false, err
	}
	existing, err := scanTranscript(transaction.QueryRowContext(ctx, `SELECT `+transcriptColumns+` FROM meeting_transcripts WHERE session_id=? AND run_id=? AND msg_id=?`, session.ID, record.RunID, record.MsgID), session.ID)
	if err == nil {
		if existing.User != record.User || existing.Stream != record.Stream || existing.Generation != record.Generation || existing.TrackID != record.TrackID || existing.Kind != record.Kind || existing.Content != record.Content || existing.Reason != record.Reason || existing.StartMS != record.StartMS || existing.DurationMS != record.DurationMS {
			return record, false, ErrTranscriptConflict
		}
		return existing, false, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return record, false, err
	}
	var lastSeq int64
	if err = transaction.QueryRowContext(ctx, `SELECT COALESCE(MAX(seq),0) FROM meeting_transcripts WHERE session_id=?`, session.ID).Scan(&lastSeq); err != nil {
		return record, false, err
	}
	record.SessionID, record.Seq, record.TS, record.TimestampBasis = session.ID, lastSeq+1, time.Now().UnixMilli(), "received_audio"
	_, err = transaction.ExecContext(ctx, `INSERT INTO meeting_transcripts (session_id,`+transcriptColumns+`) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)`, session.ID, record.Seq, record.RunID, record.MsgID, record.User, record.Stream, record.Generation, record.TrackID, record.Kind, record.Content, record.Reason, record.StartMS, record.DurationMS, record.TS)
	if err != nil {
		return record, false, err
	}
	if err = transaction.Commit(); err != nil {
		return record, false, err
	}
	return record, true, nil
}

func (store *Store) ReadTranscript(session string, after int64, through *int64, limit int) (TranscriptPage, error) {
	page := TranscriptPage{Messages: []TranscriptRecord{}, NextSeq: after}
	if after < 0 || limit < 1 || limit > 100 || (through != nil && *through < after) {
		return page, ErrChatCursor
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, &sql.TxOptions{ReadOnly: true, Isolation: sql.LevelRepeatableRead})
	if err != nil {
		return page, err
	}
	defer transaction.Rollback()
	var highWater int64
	if err = transaction.QueryRowContext(ctx, `SELECT COALESCE(MAX(seq),0) FROM meeting_transcripts WHERE session_id=?`, session).Scan(&highWater); err != nil {
		return page, err
	}
	page.ThroughSeq = highWater
	if through != nil {
		page.ThroughSeq = *through
	}
	if after > page.ThroughSeq || page.ThroughSeq > highWater {
		return page, ErrChatCursor
	}
	rows, err := transaction.QueryContext(ctx, `SELECT `+transcriptColumns+` FROM meeting_transcripts WHERE session_id=? AND seq>? AND seq<=? ORDER BY seq LIMIT ?`, session, after, page.ThroughSeq, limit)
	if err != nil {
		return page, err
	}
	defer rows.Close()
	for rows.Next() {
		record, scanErr := scanTranscript(rows, session)
		if scanErr != nil {
			return page, scanErr
		}
		page.Messages = append(page.Messages, record)
		page.NextSeq = record.Seq
	}
	if err = rows.Err(); err != nil {
		return page, err
	}
	page.HasMore = page.NextSeq < page.ThroughSeq
	return page, nil
}

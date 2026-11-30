package storage

import (
	"context"
	"database/sql"
	_ "embed"
	"errors"
	"fmt"
	"strings"
	"time"
)

//go:embed migrations/001_meeting_chat.sql
var meetingChatSchema string

var ErrChatConflict = errors.New("message identifier already has different content")
var ErrChatCursor = errors.New("invalid chat cursor")

type MeetingSession struct {
	ID        string
	Room      string
	StartedMS int64
}

type ChatRecord struct {
	SessionID string `json:"session_id"`
	Seq       int64  `json:"seq"`
	User      string `json:"user"`
	Stream    string `json:"stream"`
	MsgID     string `json:"msg_id"`
	Content   string `json:"content"`
	TS        int64  `json:"ts"`
}

type ChatPage struct {
	Messages   []ChatRecord `json:"messages"`
	NextSeq    int64        `json:"next_seq"`
	ThroughSeq int64        `json:"through_seq"`
	HasMore    bool         `json:"has_more"`
}

func (s *Store) initMeetingChatSchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	for _, statement := range strings.Split(meetingChatSchema, ";") {
		if strings.TrimSpace(statement) == "" {
			continue
		}
		if _, err := s.db.ExecContext(ctx, statement); err != nil {
			return fmt.Errorf("initialize meeting chat schema: %w", err)
		}
	}
	return nil
}

func (s *Store) AppendChat(session MeetingSession, user, stream, content, msgID string) (ChatRecord, bool, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return ChatRecord{}, false, err
	}
	defer transaction.Rollback()
	if _, err = transaction.ExecContext(ctx, `INSERT INTO meeting_sessions(id,room,started_ms)
		VALUES(?,?,?) ON DUPLICATE KEY UPDATE id=id`, session.ID, session.Room, session.StartedMS); err != nil {
		return ChatRecord{}, false, err
	}
	var lastSeq int64
	if err = transaction.QueryRowContext(ctx, `SELECT last_seq FROM meeting_sessions WHERE id=? FOR UPDATE`, session.ID).Scan(&lastSeq); err != nil {
		return ChatRecord{}, false, err
	}
	record := ChatRecord{SessionID: session.ID, User: user, Stream: stream, Content: content, MsgID: msgID}
	err = transaction.QueryRowContext(ctx, `SELECT seq,content,actor_stream,ts_ms FROM meeting_chat_messages
		WHERE session_id=? AND actor_user=? AND msg_id=?`, session.ID, user, msgID).
		Scan(&record.Seq, &record.Content, &record.Stream, &record.TS)
	if err == nil {
		if record.Content != content || record.Stream != stream {
			return ChatRecord{}, false, ErrChatConflict
		}
		return record, false, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return ChatRecord{}, false, err
	}
	record.Seq, record.TS = lastSeq+1, time.Now().UnixMilli()
	if _, err = transaction.ExecContext(ctx, `INSERT INTO meeting_chat_messages
		(session_id,seq,actor_user,actor_stream,msg_id,content,ts_ms) VALUES(?,?,?,?,?,?,?)`,
		session.ID, record.Seq, user, stream, msgID, content, record.TS); err != nil {
		return ChatRecord{}, false, err
	}
	if _, err = transaction.ExecContext(ctx, `UPDATE meeting_sessions SET last_seq=? WHERE id=?`, record.Seq, session.ID); err != nil {
		return ChatRecord{}, false, err
	}
	if err = transaction.Commit(); err != nil {
		return ChatRecord{}, false, err
	}
	return record, true, nil
}

func (s *Store) ReadChat(sessionID string, after int64, through *int64, limit int) (ChatPage, error) {
	page := ChatPage{Messages: []ChatRecord{}, NextSeq: after}
	if after < 0 || limit < 1 || limit > 100 || (through != nil && *through < after) {
		return page, ErrChatCursor
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := s.db.BeginTx(ctx, &sql.TxOptions{ReadOnly: true, Isolation: sql.LevelRepeatableRead})
	if err != nil {
		return page, err
	}
	defer transaction.Rollback()
	var highWater int64
	err = transaction.QueryRowContext(ctx, `SELECT last_seq FROM meeting_sessions WHERE id=?`, sessionID).Scan(&highWater)
	if err != nil && !errors.Is(err, sql.ErrNoRows) {
		return page, err
	}
	if through == nil {
		page.ThroughSeq = highWater
	} else {
		page.ThroughSeq = *through
	}
	if after > page.ThroughSeq || page.ThroughSeq > highWater {
		return page, ErrChatCursor
	}
	rows, err := transaction.QueryContext(ctx, `SELECT seq,actor_user,actor_stream,msg_id,content,ts_ms
		FROM meeting_chat_messages WHERE session_id=? AND seq>? AND seq<=? ORDER BY seq LIMIT ?`,
		sessionID, after, page.ThroughSeq, limit)
	if err != nil {
		return page, err
	}
	defer rows.Close()
	for rows.Next() {
		record := ChatRecord{SessionID: sessionID}
		if err = rows.Scan(&record.Seq, &record.User, &record.Stream, &record.MsgID, &record.Content, &record.TS); err != nil {
			return page, err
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

package storage

import (
	"context"
	"database/sql"
	_ "embed"
	"errors"
	"time"
)

//go:embed migrations/003_private_assistant.sql
var privateAssistantSchema string

var ErrPrivateAssistantConflict = errors.New("private turn identifier conflict")

type PrivateAssistantTurn struct {
	ID       int64  `json:"id"`
	ThreadID string `json:"thread_id"`
	TurnID   string `json:"turn_id"`
	Question string `json:"question"`
	Answer   string `json:"answer"`
	Provider string `json:"provider"`
	Model    string `json:"model"`
	TS       int64  `json:"ts"`
}

type PrivateAssistantPage struct {
	ThreadID     string                 `json:"thread_id"`
	Turns        []PrivateAssistantTurn `json:"turns"`
	NextBeforeID int64                  `json:"next_before_id"`
	HasMore      bool                   `json:"has_more"`
}

const privateAssistantColumns = "id,thread_id,turn_id,question,answer,provider,model,ts_ms"

func scanPrivateAssistant(scanner interface{ Scan(...any) error }) (PrivateAssistantTurn, error) {
	var turn PrivateAssistantTurn
	err := scanner.Scan(&turn.ID, &turn.ThreadID, &turn.TurnID, &turn.Question, &turn.Answer, &turn.Provider, &turn.Model, &turn.TS)
	return turn, err
}

func (store *Store) initPrivateAssistantSchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, privateAssistantSchema)
	return err
}

func (store *Store) SavePrivateAssistant(session MeetingSession, user string, turn PrivateAssistantTurn) (PrivateAssistantTurn, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return turn, err
	}
	defer transaction.Rollback()
	_, err = transaction.ExecContext(ctx, `INSERT INTO meeting_sessions(id,room,started_ms) VALUES(?,?,?) ON DUPLICATE KEY UPDATE id=id`, session.ID, session.Room, session.StartedMS)
	if err != nil {
		return turn, err
	}
	var lockedID string
	if err = transaction.QueryRowContext(ctx, `SELECT id FROM meeting_sessions WHERE id=? FOR UPDATE`, session.ID).Scan(&lockedID); err != nil {
		return turn, err
	}
	existing, err := scanPrivateAssistant(transaction.QueryRowContext(ctx, `SELECT `+privateAssistantColumns+` FROM meeting_private_assistant_turns WHERE session_id=? AND actor_user=? AND turn_id=?`, session.ID, user, turn.TurnID))
	if err == nil {
		if existing.ThreadID != turn.ThreadID || existing.Question != turn.Question || existing.Answer != turn.Answer || existing.Provider != turn.Provider || existing.Model != turn.Model {
			return turn, ErrPrivateAssistantConflict
		}
		return existing, nil
	}
	if !errors.Is(err, sql.ErrNoRows) {
		return turn, err
	}
	turn.TS = time.Now().UnixMilli()
	result, err := transaction.ExecContext(ctx, `INSERT INTO meeting_private_assistant_turns(session_id,actor_user,thread_id,turn_id,question,answer,provider,model,ts_ms) VALUES(?,?,?,?,?,?,?,?,?)`, session.ID, user, turn.ThreadID, turn.TurnID, turn.Question, turn.Answer, turn.Provider, turn.Model, turn.TS)
	if err != nil {
		return turn, err
	}
	if turn.ID, err = result.LastInsertId(); err != nil {
		return turn, err
	}
	return turn, transaction.Commit()
}

func (store *Store) ReadPrivateAssistant(session, user, thread string, before int64, limit int) (PrivateAssistantPage, error) {
	page := PrivateAssistantPage{ThreadID: thread, Turns: []PrivateAssistantTurn{}}
	if before < 0 || limit < 1 || limit > 10 {
		return page, errors.New("invalid private history cursor")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, &sql.TxOptions{ReadOnly: true, Isolation: sql.LevelRepeatableRead})
	if err != nil {
		return page, err
	}
	defer transaction.Rollback()
	if thread == "" {
		err = transaction.QueryRowContext(ctx, `SELECT thread_id FROM meeting_private_assistant_turns WHERE session_id=? AND actor_user=? ORDER BY id DESC LIMIT 1`, session, user).Scan(&page.ThreadID)
		if errors.Is(err, sql.ErrNoRows) {
			return page, nil
		}
		if err != nil {
			return page, err
		}
	}
	rows, err := transaction.QueryContext(ctx, `SELECT `+privateAssistantColumns+` FROM meeting_private_assistant_turns WHERE session_id=? AND actor_user=? AND thread_id=? AND (?=0 OR id<?) ORDER BY id DESC LIMIT ?`, session, user, page.ThreadID, before, before, limit+1)
	if err != nil {
		return page, err
	}
	defer rows.Close()
	for rows.Next() {
		turn, scanErr := scanPrivateAssistant(rows)
		if scanErr != nil {
			return page, scanErr
		}
		page.Turns = append(page.Turns, turn)
	}
	if err = rows.Err(); err != nil {
		return page, err
	}
	page.HasMore = len(page.Turns) > limit
	if page.HasMore {
		page.Turns = page.Turns[:limit]
	}
	for left, right := 0, len(page.Turns)-1; left < right; left, right = left+1, right-1 {
		page.Turns[left], page.Turns[right] = page.Turns[right], page.Turns[left]
	}
	if len(page.Turns) > 0 {
		page.NextBeforeID = page.Turns[0].ID
	}
	return page, nil
}

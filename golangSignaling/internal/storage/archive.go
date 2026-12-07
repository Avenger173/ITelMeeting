package storage

import (
	"context"
	_ "embed"
	"strings"
	"time"
)

//go:embed migrations/006_meeting_archives.sql
var archiveSchema string

type Archive struct {
	ID      string `json:"session_id"`
	Room    string `json:"room"`
	Started int64  `json:"started_ms"`
	Ended   int64  `json:"ended_ms"`
	State   string `json:"state"`
	Owner   string `json:"owner"`
}

func (store *Store) initArchiveSchema() error {
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	for _, statement := range strings.Split(archiveSchema, ";") {
		if strings.TrimSpace(statement) != "" {
			if _, err := store.db.ExecContext(ctx, statement); err != nil {
				return err
			}
		}
	}
	return nil
}
func (store *Store) InterruptArchives() error {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, `UPDATE meeting_archives SET state='interrupted',ended_ms=? WHERE state='active'`, time.Now().UnixMilli())
	return err
}
func (store *Store) Attendance(session MeetingSession, user, owner string, ended bool) error {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer transaction.Rollback()
	if _, err = transaction.ExecContext(ctx, `INSERT IGNORE INTO meeting_sessions(id,room,started_ms) VALUES(?,?,?)`, session.ID, session.Room, session.StartedMS); err != nil {
		return err
	}
	if _, err = transaction.ExecContext(ctx, `INSERT INTO meeting_archives(session_id,owner_user,state) VALUES(?,?,'active') ON DUPLICATE KEY UPDATE owner_user=IF(owner_user='',VALUES(owner_user),owner_user)`, session.ID, owner); err != nil {
		return err
	}
	if user != "" {
		if _, err = transaction.ExecContext(ctx, `INSERT IGNORE INTO meeting_participants(session_id,actor_user,joined_ms) VALUES(?,?,?)`, session.ID, user, time.Now().UnixMilli()); err != nil {
			return err
		}
	}
	if ended {
		if _, err = transaction.ExecContext(ctx, `UPDATE meeting_archives SET state='ended',ended_ms=? WHERE session_id=?`, time.Now().UnixMilli(), session.ID); err != nil {
			return err
		}
	}
	return transaction.Commit()
}
func (store *Store) Archives(user string, before int64, limit int, session string, cursor ...string) ([]Archive, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	boundary := ""
	if len(cursor) > 0 {
		boundary = cursor[0]
	}
	rows, err := store.db.QueryContext(ctx, `SELECT s.id,s.room,s.started_ms,a.ended_ms,a.state,a.owner_user FROM meeting_sessions s JOIN meeting_archives a ON a.session_id=s.id JOIN meeting_participants p ON p.session_id=s.id WHERE p.actor_user=? AND p.revoked=0 AND (?=0 OR s.started_ms<? OR (s.started_ms=? AND s.id<?)) AND (?='' OR s.id=?) ORDER BY s.started_ms DESC,s.id DESC LIMIT ?`, user, before, before, before, boundary, session, session, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	result := []Archive{}
	for rows.Next() {
		var row Archive
		if err = rows.Scan(&row.ID, &row.Room, &row.Started, &row.Ended, &row.State, &row.Owner); err != nil {
			return nil, err
		}
		result = append(result, row)
	}
	return result, rows.Err()
}

func (store *Store) RevokeArchive(session MeetingSession, user string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	transaction, err := store.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer transaction.Rollback()
	if _, err = transaction.ExecContext(ctx, `INSERT IGNORE INTO meeting_sessions(id,room,started_ms) VALUES(?,?,?)`, session.ID, session.Room, session.StartedMS); err != nil {
		return err
	}
	if _, err = transaction.ExecContext(ctx, `INSERT INTO meeting_participants(session_id,actor_user,joined_ms,revoked) VALUES(?,?,?,1) ON DUPLICATE KEY UPDATE revoked=1`, session.ID, user, time.Now().UnixMilli()); err != nil {
		return err
	}
	return transaction.Commit()
}
func (store *Store) ArchiveMembers(session string) ([]string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	rows, err := store.db.QueryContext(ctx, `SELECT actor_user FROM meeting_participants WHERE session_id=? ORDER BY actor_user LIMIT 200`, session)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	result := []string{}
	for rows.Next() {
		var user string
		if err = rows.Scan(&user); err != nil {
			return nil, err
		}
		result = append(result, user)
	}
	return result, rows.Err()
}

func (store *Store) ArchivePrivate(session, user string, before int64) (PrivateAssistantPage, error) {
	page := PrivateAssistantPage{Turns: []PrivateAssistantTurn{}}
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	rows, err := store.db.QueryContext(ctx, `SELECT `+privateAssistantColumns+` FROM meeting_private_assistant_turns WHERE session_id=? AND actor_user=? AND (?=0 OR id<?) ORDER BY id DESC LIMIT 11`, session, user, before, before)
	if err != nil {
		return page, err
	}
	defer rows.Close()
	for rows.Next() {
		turn, err := scanPrivateAssistant(rows)
		if err != nil {
			return page, err
		}
		page.Turns = append(page.Turns, turn)
	}
	if err = rows.Err(); err != nil {
		return page, err
	}
	page.HasMore = len(page.Turns) > 10
	if page.HasMore {
		page.Turns = page.Turns[:10]
	}
	for left, right := 0, len(page.Turns)-1; left < right; left, right = left+1, right-1 {
		page.Turns[left], page.Turns[right] = page.Turns[right], page.Turns[left]
	}
	if len(page.Turns) > 0 {
		page.NextBeforeID = page.Turns[0].ID
	}
	return page, nil
}

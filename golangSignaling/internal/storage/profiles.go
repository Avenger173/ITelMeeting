package storage

import (
	"context"
	"strings"
	"time"
)

type Profile struct {
	User   string `json:"user"`
	Avatar string `json:"avatar"`
}

func (store *Store) initProfileSchema() error {
	_, err := store.db.Exec(`CREATE TABLE IF NOT EXISTS user_profiles (
 actor_user VARCHAR(128) COLLATE utf8mb4_bin PRIMARY KEY,
 avatar MEDIUMTEXT NOT NULL
 ) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4`)
	return err
}

func (store *Store) Profiles(viewer string, users []string) ([]Profile, error) {
	result := []Profile{}
	if len(users) == 0 || len(users) > 8 {
		return result, nil
	}
	arguments := []any{}
	for _, user := range users {
		arguments = append(arguments, user)
	}
	arguments = append(arguments, viewer, viewer)
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	rows, err := store.db.QueryContext(ctx, `SELECT u.user,COALESCE(p.avatar,'') FROM users u
 LEFT JOIN user_profiles p ON BINARY p.actor_user=BINARY u.user
 WHERE u.user IN (`+strings.TrimSuffix(strings.Repeat("?,", len(users)), ",")+`) AND
 (BINARY u.user=BINARY ? OR EXISTS (
 SELECT 1 FROM meeting_participants own JOIN meeting_participants peer ON own.session_id=peer.session_id
 WHERE BINARY own.actor_user=BINARY ? AND BINARY peer.actor_user=BINARY u.user AND own.revoked=0 AND peer.revoked=0))`, arguments...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	for rows.Next() {
		var profile Profile
		if err = rows.Scan(&profile.User, &profile.Avatar); err != nil {
			return nil, err
		}
		result = append(result, profile)
	}
	return result, rows.Err()
}

func (store *Store) UpdateAvatar(user, avatar string) error {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
	defer cancel()
	_, err := store.db.ExecContext(ctx, `INSERT INTO user_profiles(actor_user,avatar) VALUES(?,?) ON DUPLICATE KEY UPDATE avatar=VALUES(avatar)`, user, avatar)
	return err
}

package storage

import "database/sql"

func (store *Store) initLoginSchema() error {
	_, err := store.db.Exec(`CREATE TABLE IF NOT EXISTS account_login_sessions(
		actor_user VARCHAR(128) PRIMARY KEY,
		token_hash BINARY(32) NOT NULL UNIQUE,
		password_hash VARCHAR(128) NOT NULL,
		expires_ms BIGINT NOT NULL
	) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4`)
	return err
}

func (store *Store) SaveLogin(user string, digest [32]byte, passwordHash string, expires int64) error {
	_, err := store.db.Exec(`INSERT INTO account_login_sessions(actor_user,token_hash,password_hash,expires_ms)
		VALUES(?,?,?,?) ON DUPLICATE KEY UPDATE token_hash=VALUES(token_hash),password_hash=VALUES(password_hash),expires_ms=VALUES(expires_ms)`, user, digest[:], passwordHash, expires)
	return err
}

func (store *Store) FindLogin(digest [32]byte, now int64) (User, bool, error) {
	var user User
	err := store.db.QueryRow(`SELECT users.user,users.password_hash,users.role FROM account_login_sessions AS login
		JOIN users ON users.user=login.actor_user AND users.password_hash=login.password_hash
		WHERE login.token_hash=? AND login.expires_ms>?`, digest[:], now).Scan(&user.User, &user.PasswordHash, &user.Role)
	if err == sql.ErrNoRows {
		return User{}, false, nil
	}
	return user, err == nil, err
}

func (store *Store) RefreshLogin(digest [32]byte, now, expires int64) (bool, error) {
	result, err := store.db.Exec(`UPDATE account_login_sessions SET expires_ms=GREATEST(expires_ms+1,?) WHERE token_hash=? AND expires_ms>?`, expires, digest[:], now)
	if err != nil {
		return false, err
	}
	count, err := result.RowsAffected()
	return count > 0, err
}

func (store *Store) RevokeLogin(digest [32]byte) error {
	_, err := store.db.Exec(`DELETE FROM account_login_sessions WHERE token_hash=?`, digest[:])
	return err
}

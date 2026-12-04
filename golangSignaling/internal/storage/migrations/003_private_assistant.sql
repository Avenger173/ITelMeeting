CREATE TABLE IF NOT EXISTS meeting_private_assistant_turns (
    id BIGINT PRIMARY KEY AUTO_INCREMENT,
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    thread_id VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    turn_id VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    question TEXT NOT NULL,
    answer MEDIUMTEXT NOT NULL,
    provider VARCHAR(128) NOT NULL,
    model VARCHAR(128) NOT NULL,
    ts_ms BIGINT NOT NULL,
    UNIQUE KEY idx_private_assistant_turn (session_id, actor_user, turn_id),
    INDEX idx_private_assistant_thread (session_id, actor_user, thread_id, id),
    CONSTRAINT fk_private_assistant_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

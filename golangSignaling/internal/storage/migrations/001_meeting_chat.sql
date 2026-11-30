CREATE TABLE IF NOT EXISTS meeting_sessions (
    id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PRIMARY KEY,
    room VARCHAR(128) NOT NULL,
    started_ms BIGINT NOT NULL,
    last_seq BIGINT NOT NULL DEFAULT 0,
    INDEX idx_meeting_sessions_room_started (room, started_ms)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

CREATE TABLE IF NOT EXISTS meeting_chat_messages (
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    seq BIGINT NOT NULL,
    actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    actor_stream VARCHAR(191) NOT NULL,
    msg_id VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    content TEXT NOT NULL,
    ts_ms BIGINT NOT NULL,
    PRIMARY KEY (session_id, seq),
    UNIQUE KEY idx_meeting_chat_message (session_id, actor_user, msg_id),
    CONSTRAINT fk_meeting_chat_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

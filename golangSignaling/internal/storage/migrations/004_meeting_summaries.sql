CREATE TABLE IF NOT EXISTS meeting_summaries (
    id BIGINT PRIMARY KEY AUTO_INCREMENT,
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_key CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    ts_ms BIGINT NOT NULL,
    provider VARCHAR(128) NOT NULL,
    model VARCHAR(128) NOT NULL,
    content_json MEDIUMTEXT NOT NULL,
    UNIQUE KEY idx_summary_request (session_id, request_key),
    INDEX idx_summary_session (session_id, id),
    CONSTRAINT fk_summary_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

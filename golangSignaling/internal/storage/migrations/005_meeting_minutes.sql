CREATE TABLE IF NOT EXISTS meeting_minutes (
    id BIGINT PRIMARY KEY AUTO_INCREMENT,
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision BIGINT NOT NULL,
    request_key CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    payload_hash CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    summary_id BIGINT NOT NULL,
    actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    ts_ms BIGINT NOT NULL,
    document_json MEDIUMTEXT NOT NULL,
    UNIQUE KEY idx_minutes_revision (session_id, revision),
    UNIQUE KEY idx_minutes_request (session_id, request_key),
    CONSTRAINT fk_minutes_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id),
    CONSTRAINT fk_minutes_summary FOREIGN KEY (summary_id) REFERENCES meeting_summaries(id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

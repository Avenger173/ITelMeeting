CREATE TABLE IF NOT EXISTS meeting_transcripts (
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    seq BIGINT NOT NULL,
    run_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    msg_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
    actor_stream VARCHAR(191) NOT NULL,
    generation VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    track_id VARCHAR(128) NOT NULL,
    kind VARCHAR(16) NOT NULL,
    content TEXT NOT NULL,
    reason VARCHAR(64) NOT NULL,
    start_ms BIGINT NOT NULL,
    duration_ms INT NOT NULL,
    ts_ms BIGINT NOT NULL,
    PRIMARY KEY (session_id, seq),
    UNIQUE KEY idx_transcript_message (session_id, run_id, msg_id),
    CONSTRAINT fk_transcript_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

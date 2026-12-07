CREATE TABLE IF NOT EXISTS meeting_archives (
 session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PRIMARY KEY,
 owner_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
 ended_ms BIGINT NOT NULL DEFAULT 0,
 state VARCHAR(20) NOT NULL,
 CONSTRAINT fk_archive_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
CREATE TABLE IF NOT EXISTS meeting_participants (
 session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 actor_user VARCHAR(128) COLLATE utf8mb4_bin NOT NULL,
 joined_ms BIGINT NOT NULL,
 revoked TINYINT NOT NULL DEFAULT 0,
 PRIMARY KEY(session_id,actor_user),
 INDEX idx_participant_user(actor_user,session_id),
 CONSTRAINT fk_participant_session FOREIGN KEY (session_id) REFERENCES meeting_sessions(id) ON DELETE CASCADE
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
INSERT IGNORE INTO meeting_archives(session_id,owner_user,state) SELECT id,'','legacy' FROM meeting_sessions;
INSERT IGNORE INTO meeting_participants(session_id,actor_user,joined_ms) SELECT session_id,actor_user,MIN(ts_ms) FROM meeting_chat_messages GROUP BY session_id,actor_user;
INSERT IGNORE INTO meeting_participants(session_id,actor_user,joined_ms) SELECT session_id,actor_user,MIN(start_ms) FROM meeting_transcripts WHERE kind='speech' GROUP BY session_id,actor_user;
INSERT IGNORE INTO meeting_participants(session_id,actor_user,joined_ms) SELECT session_id,actor_user,MIN(ts_ms) FROM meeting_private_assistant_turns GROUP BY session_id,actor_user;

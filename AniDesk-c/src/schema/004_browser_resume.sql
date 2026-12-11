ALTER TABLE backlog_records ADD COLUMN last_position_seconds REAL NOT NULL DEFAULT 0;
ALTER TABLE backlog_records ADD COLUMN last_watch_completed INTEGER NOT NULL DEFAULT 1;
ALTER TABLE backlog_records ADD COLUMN browser_completed_at TEXT NOT NULL DEFAULT '';
UPDATE backlog_records SET browser_completed_at=last_watched_at;

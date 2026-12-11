ALTER TABLE backlog_records ADD COLUMN last_watched_url TEXT NOT NULL DEFAULT '';
ALTER TABLE backlog_records ADD COLUMN last_watched_episode INTEGER NOT NULL DEFAULT 0;
ALTER TABLE backlog_records ADD COLUMN last_watched_at TEXT NOT NULL DEFAULT '';
CREATE TABLE browser_watch_events (
    event_id TEXT PRIMARY KEY,
    anime_id TEXT NOT NULL REFERENCES backlog_records(anime_id) ON DELETE CASCADE,
    completed_at TEXT NOT NULL
);

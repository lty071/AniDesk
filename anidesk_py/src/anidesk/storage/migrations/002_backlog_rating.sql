ALTER TABLE archive_records ADD COLUMN rating REAL CHECK(rating IS NULL OR (rating >= 0 AND rating <= 10));
CREATE TABLE backlog_records (
    anime_id TEXT PRIMARY KEY REFERENCES anime(id) ON DELETE CASCADE,
    watched_episode INTEGER NOT NULL DEFAULT 0 CHECK(watched_episode >= 0),
    updated_at TEXT NOT NULL
);
CREATE TABLE airing_metadata (
    anime_id TEXT PRIMARY KEY REFERENCES anime(id) ON DELETE CASCADE,
    status TEXT NOT NULL DEFAULT 'UNKNOWN',
    total_episodes INTEGER,
    end_date TEXT NOT NULL DEFAULT '',
    updated_at TEXT NOT NULL
);

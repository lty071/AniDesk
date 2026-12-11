CREATE TABLE browser_watch_progress (
    anime_id TEXT PRIMARY KEY REFERENCES anime(id) ON DELETE CASCADE,
    watched_episode INTEGER NOT NULL DEFAULT 0,
    last_watched_url TEXT NOT NULL DEFAULT '',
    last_watched_episode INTEGER NOT NULL DEFAULT 0,
    last_watched_at TEXT NOT NULL DEFAULT '',
    last_position_seconds REAL NOT NULL DEFAULT 0,
    last_watch_completed INTEGER NOT NULL DEFAULT 1,
    browser_completed_at TEXT NOT NULL DEFAULT ''
);
INSERT INTO browser_watch_progress
SELECT anime_id, watched_episode, last_watched_url, last_watched_episode, last_watched_at,
       last_position_seconds, last_watch_completed, browser_completed_at
FROM backlog_records WHERE last_watched_url <> '';

CREATE TABLE shared_browser_watch_events (
    event_id TEXT PRIMARY KEY,
    anime_id TEXT NOT NULL REFERENCES browser_watch_progress(anime_id) ON DELETE CASCADE,
    completed_at TEXT NOT NULL
);
INSERT INTO shared_browser_watch_events
SELECT e.event_id, e.anime_id, e.completed_at FROM browser_watch_events e
JOIN browser_watch_progress p ON p.anime_id=e.anime_id;

CREATE TRIGGER clean_watch_after_unfollow AFTER DELETE ON follow_records
WHEN NOT EXISTS (SELECT 1 FROM backlog_records WHERE anime_id=OLD.anime_id)
BEGIN
    DELETE FROM browser_watch_progress WHERE anime_id=OLD.anime_id;
END;
CREATE TRIGGER clean_watch_after_backlog_removal AFTER DELETE ON backlog_records
WHEN NOT EXISTS (SELECT 1 FROM follow_records WHERE anime_id=OLD.anime_id)
BEGIN
    DELETE FROM browser_watch_progress WHERE anime_id=OLD.anime_id;
END;

#include <assert.h>
#include <stdio.h>
#include <windows.h>
#include <sqlite3.h>

#include "schedule.h"

static const char fixture[] =
    "PRAGMA journal_mode = WAL;"
    "CREATE TABLE anime(id TEXT PRIMARY KEY, title_cn TEXT, title_native TEXT);"
    "CREATE TABLE follow_records(anime_id TEXT PRIMARY KEY, manual_air_at TEXT);"
    "CREATE TABLE episode_schedules(anime_id TEXT, episode INTEGER, air_at TEXT, source TEXT);"
    "CREATE TABLE playback_links(id TEXT PRIMARY KEY, anime_id TEXT, url TEXT, sort_order INTEGER, is_default INTEGER);"
    "INSERT INTO anime VALUES ('normal', '样本作品', ''), ('manual', '', '手动条目'),"
    "    ('estimated', '预计条目', ''), ('future-override', '下次更新', ''), ('unfollowed', '未追更', '');"
    "INSERT INTO follow_records VALUES ('normal', NULL),"
    "    ('manual', datetime('2027-01-15 12:30:00','utc')) , ('estimated', ''),"
    "    ('future-override', datetime('2027-01-16 01:00:00','utc'));"
    "INSERT INTO episode_schedules VALUES"
    "    ('normal', 4, datetime('2027-01-14 23:50:00','utc'), 'anilist'),"
    "    ('normal', 5, datetime('2027-01-15 00:05:00','utc'), 'anilist'),"
    "    ('normal', 5, datetime('2027-01-15 00:05:00','utc'), 'estimated'),"
    "    ('normal', 6, datetime('2027-01-15 22:00:00','utc'), 'anilist'),"
    "    ('normal', 7, datetime('2027-01-16 00:00:00','utc'), 'anilist'),"
    "    ('normal', 8, 'invalid', 'anilist'),"
    "    ('manual', 8, datetime('2027-01-15 10:00:00','utc'), 'anilist'),"
    "    ('estimated', 0, datetime('2027-01-15 16:00:00','utc'), 'estimated'),"
    "    ('future-override', 3, datetime('2027-01-15 18:00:00','utc'), 'anilist'),"
    "    ('unfollowed', 2, datetime('2027-01-15 20:00:00','utc'), 'anilist');"
    "INSERT INTO playback_links VALUES"
    "    ('secondary', 'normal', 'https://example.test/alternate', 0, 0),"
    "    ('primary', 'normal', 'HTTPS://example.test/default?episode=5&source=saved', 3, 1),"
    "    ('invalid', 'manual', 'file:///C:/Temp/blocked', 0, 1),"
    "    ('fallback', 'manual', 'http://example.test/valid', 1, 0);";

int wmain(int argc, wchar_t **argv)
{
    assert(argc == 2);
    const wchar_t *path = argv[1];
    UpdateList updates;
    assert(load_updates(path, "2027-01-15", &updates) == SCHEDULE_MISSING);
    assert(updates.count == 0);

    sqlite3 *database;
    assert(sqlite3_open16(path, &database) == SQLITE_OK);
    assert(sqlite3_exec(database, "CREATE TABLE invalid_schema(a);", NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    assert(load_updates(path, "2027-01-15", &updates) == SCHEDULE_UNREADABLE);
    assert(updates.count == 0);

    assert(sqlite3_open16(path, &database) == SQLITE_OK);
    assert(sqlite3_exec(database, fixture, NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    assert(load_updates(path, "2027-01-15", &updates) == SCHEDULE_OK);
    assert(updates.count == 4);

    const Update *rows = updates.items;
    assert(wcscmp(rows[0].title, L"样本作品") == 0);
    assert(wcscmp(rows[0].time, L"00:05") == 0 && rows[0].episode == 5);
    assert(rows[0].manual == 0 && rows[0].estimated == 0);
    assert(rows[0].playback_url && wcscmp(rows[0].playback_url, L"HTTPS://example.test/default?episode=5&source=saved") == 0);
    assert(wcscmp(rows[1].title, L"手动条目") == 0);
    assert(wcscmp(rows[1].time, L"12:30") == 0 && rows[1].manual == 1 && rows[1].episode == 0);
    assert(rows[1].playback_url && wcscmp(rows[1].playback_url, L"http://example.test/valid") == 0);
    assert(rows[2].estimated == 1 && rows[2].playback_url == NULL);
    assert(rows[3].episode == 6 && wcscmp(rows[3].time, L"22:00") == 0);
    free_updates(&updates);

    assert(load_updates(path, "2027-01-17", &updates) == SCHEDULE_OK);
    assert(updates.count == 0);
    free_updates(&updates);

    puts("Schedule tests passed (local dates, manual overrides, links and read-only snapshots).");

    assert(sqlite3_open16(path, &database) == SQLITE_OK);
    const char extra_columns[] =
        "ALTER TABLE anime ADD COLUMN summary TEXT NOT NULL DEFAULT '';"
        "ALTER TABLE anime ADD COLUMN cover_url TEXT NOT NULL DEFAULT '';"
        "ALTER TABLE anime ADD COLUMN cover_data TEXT NOT NULL DEFAULT '';"
        "ALTER TABLE anime ADD COLUMN anilist_id INTEGER;"
        "ALTER TABLE anime ADD COLUMN start_date TEXT NOT NULL DEFAULT '';"
        "ALTER TABLE playback_links ADD COLUMN name TEXT NOT NULL DEFAULT 'Test';"
        "UPDATE anime SET cover_url='https://example.test/asset.PNG?size=small' WHERE id='normal';"
        "INSERT INTO anime(id, title_cn, title_native) VALUES ('empty', '暂无日程', '');"
        "INSERT INTO follow_records VALUES ('empty', NULL);";
    assert(sqlite3_exec(database, extra_columns, NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    Day monday = calendar_day((SYSTEMTIME){.wYear = 2027, .wMonth = 1, .wDay = 11});
    assert(calendar_monday(monday + 4) == monday);
    Following following;
    assert(load_following(path, monday, &following) == SCHEDULE_OK);
    assert(following.work_count == 5 && following.airing_count == 7);
    size_t normal = SIZE_MAX;
    size_t manual = SIZE_MAX;
    size_t empty = SIZE_MAX;
    for (size_t i = 0; i < following.work_count; ++i) {
        if (wcscmp(following.works[i].id, L"normal") == 0) normal = i;
        if (wcscmp(following.works[i].id, L"manual") == 0) manual = i;
        if (wcscmp(following.works[i].id, L"empty") == 0) empty = i;
    }
    assert(normal < following.work_count && manual < following.work_count && empty < following.work_count);
    assert(following.works[normal].link_count == 2 && following.works[normal].links[0].preferred);
    assert(wcscmp(following.works[normal].cover_key + 64, L".png") == 0);
    assert(following.works[manual].link_count == 1 && !following.works[manual].links[0].preferred);
    assert(following.works[empty].link_count == 0);
    size_t manual_count = 0, normal_fifth = 0;
    for (size_t i = 0; i < following.airing_count; ++i) {
        const Airing *airing = &following.airings[i];
        assert(airing->day >= monday && airing->day < monday + 7);
        if (airing->work == manual) {
            ++manual_count;
            assert(airing->manual && airing->episode == 0 && airing->day == monday + 4);
        }
        if (airing->work == normal && airing->episode == 5) { ++normal_fifth; assert(!airing->estimated); }
    }
    assert(manual_count == 1 && normal_fifth == 1);
    free_following(&following);
    assert(load_following(path, monday + 7, &following) == SCHEDULE_OK);
    assert(following.work_count == 5 && following.airing_count == 0);
    free_following(&following);

    assert(sqlite3_open16(path, &database) == SQLITE_OK);
    const char watch_progress[] = "CREATE TABLE browser_watch_progress(anime_id TEXT PRIMARY KEY, watched_episode INTEGER,"
        " last_watched_url TEXT, last_watched_episode INTEGER, last_position_seconds REAL, last_watch_completed INTEGER);"
        " INSERT INTO browser_watch_progress VALUES ('normal', 7, 'https://example.test/resume', 8, 505.5, 0);";
    assert(sqlite3_exec(database, watch_progress, NULL, NULL, NULL) == SQLITE_OK);
    assert(sqlite3_close(database) == SQLITE_OK);
    assert(load_following(path, monday, &following) == SCHEDULE_OK);
    const FollowedWork *resume = &following.works[normal];
    assert(resume->resume_url && wcscmp(resume->resume_url, L"https://example.test/resume") == 0);
    assert(resume->resume_episode == 8 && resume->watched_episode == 7 && resume->position_seconds == 505 && !resume->completed);
    free_following(&following);

    assert(sqlite3_open16(path, &database) == SQLITE_OK);
    assert(sqlite3_exec(database, "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
        " INSERT INTO episode_schedules VALUES('empty',1,datetime('2027-01-15 20:00:00','utc'),'anilist');",
        NULL, NULL, NULL) == SQLITE_OK);
    /* The renderer reads committed changes even while the background writer holds a WAL. */
    assert(load_following(path, monday, &following) == SCHEDULE_OK && following.airing_count == 8);
    free_following(&following);
    assert(sqlite3_close(database) == SQLITE_OK);
    puts("Weekly following tests passed (date navigation, unscheduled works, covers, addresses and saved viewing progress).");
    return 0;
}

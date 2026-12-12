#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "backup.h"
#include "schedule.h"
#include "storage.h"
#include "data_location.h"
#include "sync.h"

typedef enum { ONLINE, OFFLINE, INTERRUPTED, THROTTLED } TestNetwork;

typedef struct {
    TestNetwork mode;
    sqlite3_int64 epoch;
    char broadcasts[700];
    unsigned ani_requests;
} FakeNetwork;

static SyncResponse reply(int status, const char *document)
{
    return (SyncResponse){ .status = status, .body = document ? _strdup(document) : NULL };
}

static SyncResponse fake_request(void *context, const wchar_t *url, const char *body)
{
    FakeNetwork *network = context;
    if (!body) {
        if (network->mode != ONLINE) return reply(0, NULL);
        if (wcsstr(url, L"/calendar")) return reply(200, "["
            "{\"weekday\":{\"id\":1},\"items\":[]},{\"weekday\":{\"id\":2},\"items\":[]},"
            "{\"weekday\":{\"id\":3},\"items\":[{\"id\":302}]},{\"weekday\":{\"id\":4},\"items\":[]},"
            "{\"weekday\":{\"id\":5},\"items\":[]},{\"weekday\":{\"id\":6},\"items\":[]},"
            "{\"weekday\":{\"id\":7},\"items\":[]}]");
        return reply(200, network->broadcasts);
    }
    ++network->ani_requests;
    if (network->mode == OFFLINE) return reply(0, NULL);
    if (network->mode == THROTTLED) return (SyncResponse){.status = 429, .retry_after = 120};
    if (strstr(body, "Candidates")) {
        if (strstr(body, "预计")) return reply(200, "{\"data\":{\"Page\":{\"media\":[{\"id\":77,"
            "\"title\":{\"native\":\"预计\"},\"seasonYear\":2026,\"season\":\"FALL\"}]}}}");
        return reply(200, "{\"data\":{\"Page\":{\"media\":[]}}}");
    }
    if (strstr(body, "\"id\":77")) return reply(200, "{\"data\":{\"Media\":{\"id\":77,\"status\":\"RELEASING\","
        "\"episodes\":13,\"endDate\":null},\"Page\":{\"pageInfo\":{\"hasNextPage\":false},\"airingSchedules\":[]}}}");
    if (network->mode == INTERRUPTED && strstr(body, "\"page\":2")) return reply(503, NULL);
    char response[490];
    bool more = network->mode == INTERRUPTED;
    snprintf(response, sizeof response, "{\"data\":{\"Media\":{\"id\":42,\"status\":\"RELEASING\",\"episodes\":13,"
        "\"endDate\":{\"year\":null,\"month\":null,\"day\":null}},\"Page\":{\"pageInfo\":{\"hasNextPage\":%s},"
        "\"airingSchedules\":[{\"episode\":%d,\"airingAt\":%lld}]}}}", more ? "true" : "false", more ? 12 : 4,
        (long long)(network->epoch + 3600));
    return reply(200, response);
}

static int scalar(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *row = NULL;
    assert(sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK);
    assert(sqlite3_step(row) == SQLITE_ROW);
    int value = sqlite3_column_int(row, 0);
    sqlite3_finalize(row);
    return value;
}

static void location(wchar_t *path, const wchar_t *directory, const wchar_t *name)
{
    assert(swprintf(path, PORTABLE_PATH_LENGTH, L"%ls\\%ls", directory, name) > 0);
}

int wmain(int argc, wchar_t **argv)
{
    assert(argc == 2);
    wchar_t database[PORTABLE_PATH_LENGTH], portable[PORTABLE_PATH_LENGTH];
    assert(CreateDirectoryW(argv[1], NULL));
    location(portable, argv[1], L"data-c");
    location(database, portable, L"anidesk.db");
    sqlite3 *db = storage_open(database);
    assert(db && scalar(db, "SELECT max(version) FROM schema_migrations") == 5);
    assert(storage_exec(db,
        "INSERT INTO anime(id,bgm_id,anilist_id,title_cn,title_native,season_year,season,start_date,updated_at) VALUES"
        " ('main',300,42,'在播','在播',2026,'FALL',date('now','-28 days'),'2026-01-01T00:00:00Z'),"
        " ('forecast',301,NULL,'预计','预计',2026,'FALL',date('now','-10 days'),'2026-01-01T00:00:00Z'),"
        " ('weekday',302,NULL,'参考','参考',2026,'FALL',date('now','-10 days'),'2026-01-01T00:00:00Z'),"
        " ('review',303,NULL,'仓库','仓库',2026,'FALL','','2026-01-01T00:00:00Z');"
        "INSERT INTO follow_records SELECT id,1,NULL,NULL,NULL,NULL,updated_at,updated_at FROM anime WHERE id<>'review';"
        "INSERT INTO episode_schedules VALUES('history','main',1,datetime('now','-12 days'),'anilist','2026-01-01T00:00:00Z'),"
        " ('stale','main',3,datetime('now','+9 days'),'anilist','2026-01-01T00:00:00Z');"
        "INSERT INTO playback_links VALUES('a','main','原链接','https://example.test/watch',0,1,'2026-01-01T00:00:00Z');"
        "INSERT INTO archive_records(anime_id,finished_at,note,source,updated_at,rating)"
        " VALUES('review','2026-10-01','看完了。'||char(10)||'另一行 🌙','manual','2026-10-01T00:00:00Z',9.5);"
        "INSERT INTO backlog_records(anime_id,watched_episode,updated_at) VALUES('main',3,'2026-10-01T00:00:00Z');"
        "INSERT INTO browser_watch_progress VALUES('main',3,'https://www.agedm.io/play/654/1/4',4,"
        " '2026-10-02T00:00:00Z',505.5,0,'')"));
    sqlite3_stmt *date = NULL;
    assert(sqlite3_prepare_v2(db, "SELECT strftime('%Y-%m-%dT%H:%M:%SZ','now','+2 hours')", -1, &date, NULL) == SQLITE_OK);
    assert(sqlite3_step(date) == SQLITE_ROW);
    FakeNetwork network = { .epoch = (sqlite3_int64)time(NULL) };
    snprintf(network.broadcasts, sizeof network.broadcasts,
        "{\"items\":[{\"sites\":[{\"site\":\"bangumi\",\"id\":\"301\"}],\"broadcast\":\"R/%s/P7D\",\"end\":\"\"}]}",
        sqlite3_column_text(date, 0));
    sqlite3_finalize(date);
    wchar_t installed[MAX_PATH], settings[MAX_PATH], original[MAX_PATH];
    assert(swprintf(installed, MAX_PATH, L"%ls\\installed.db", argv[1]) > 0);
    assert(swprintf(settings, MAX_PATH, L"%ls\\settings.ini", argv[1]) > 0);
    assert(swprintf(original, MAX_PATH, L"%ls\\settings.ini", portable) > 0);
    assert(WritePrivateProfileStringW(L"appearance", L"theme", L"sakura", original));
    assert(!storage_import_portable(argv[1], installed, settings));
    assert(storage_import_portable(portable, installed, settings));
    assert(!storage_import_portable(portable, installed, settings));
    assert(GetFileAttributesW(settings) != INVALID_FILE_ATTRIBUTES);
    sqlite3 *copy = storage_read(installed);
    assert(copy && scalar(copy, "SELECT count(*) FROM follow_records") == 3);
    assert(scalar(copy, "SELECT count(*) FROM archive_records WHERE rating=9.5") == 1);
    assert(scalar(copy, "SELECT count(*) FROM browser_watch_progress WHERE last_position_seconds=505.5") == 1);
    sqlite3_close(copy);
    assert(scalar(db, "SELECT count(*) FROM backlog_records") == 1);
    puts("Portable migration passed (open WAL, settings, resume, archive and no overwrite).");
    DataLocation layout = {0};
    wchar_t moved[MAX_PATH], active[MAX_PATH], next[MAX_PATH], file[MAX_PATH];
    assert(swprintf(layout.file, MAX_PATH, L"%ls\\data-location.txt", argv[1]) > 0);
    assert(swprintf(layout.standard, MAX_PATH, L"%ls\\Data", argv[1]) > 0);
    wcscpy(layout.legacy, portable);
    assert(swprintf(moved, MAX_PATH, L"%ls\\新位置 01", argv[1]) > 0);
    assert(swprintf(next, MAX_PATH, L"%ls\\Data\\nested", argv[1]) > 0);
    assert(swprintf(file, MAX_PATH, L"%ls\\covers", portable) > 0 && CreateDirectoryW(file, NULL));
    assert(swprintf(file, MAX_PATH, L"%ls\\covers\\a.jpg", portable) > 0 && CopyFileW(original, file, TRUE));
    assert(storage_snapshot(database, portable, L"migration-test"));
    assert(location_configure(&layout, layout.standard, true));
    assert(location_read(&layout, active, true) && !wcscmp(active, layout.standard));
    assert(!location_configure(&layout, next, false));
    assert(!location_configure(&layout, portable, false));
    // Force a failure at the last step, after all data has been copied and verified.
    HANDLE held = CreateFileW(layout.file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(held != INVALID_HANDLE_VALUE && !location_configure(&layout, moved, false));
    CloseHandle(held);
    assert(location_empty(moved));
    assert(location_read(&layout, active, false) && !wcscmp(active, layout.standard));
    assert(location_configure(&layout, moved, false));
    assert(location_read(&layout, active, true) && !wcscmp(active, moved));
    assert(swprintf(file, MAX_PATH, L"%ls\\anidesk.db", moved) > 0 && storage_valid_copy(file));
    copy = storage_read(file);
    assert(copy && scalar(copy, "SELECT count(*) FROM browser_watch_progress WHERE last_position_seconds=505.5") == 1);
    sqlite3_close(copy);
    assert(swprintf(file, MAX_PATH, L"%ls\\settings.ini", moved) > 0 && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);
    assert(swprintf(file, MAX_PATH, L"%ls\\covers\\a.jpg", moved) > 0 && GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES);
    assert(swprintf(file, MAX_PATH, L"%ls\\backups", moved) > 0 && !location_empty(file));
    assert(swprintf(file, MAX_PATH, L"%ls\\anidesk.db", layout.standard) > 0 && storage_valid_copy(file));
    assert(scalar(db, "SELECT count(*) FROM follow_records") == 3);
    puts("Data relocation passed (legacy, WAL, custom Unicode directory, no nesting/overwrite, rollback, covers and backups).");
    sqlite3_close(db);

    SyncReport online = sync_schedule(database, fake_request, &network, NULL);
    assert(online.updated == 2 && online.unmatched == 1 && online.failed == 0 && online.refreshed_sources == 2);
    db = storage_read(database);
    assert(db && scalar(db, "SELECT count(*) FROM episode_schedules WHERE episode IN (1,4)") == 2);
    assert(scalar(db, "SELECT count(*) FROM episode_schedules WHERE episode=3") == 0);
    assert(scalar(db, "SELECT count(*) FROM c_broadcast_rules WHERE bgm_id=301 AND recurrence='P7D'") == 1);
    assert(scalar(db, "SELECT count(*) FROM c_bangumi_days WHERE bgm_id=302 AND weekday=3") == 1);
    assert(scalar(db, "SELECT anilist_id FROM anime WHERE id='forecast'") == 77);
    sqlite3_close(db);

    network.mode = INTERRUPTED;
    SyncReport interrupted = sync_schedule(database, fake_request, &network, NULL);
    assert(interrupted.updated == 1 && interrupted.failed >= 1);
    network.mode = OFFLINE;
    SyncReport offline = sync_schedule(database, fake_request, &network, NULL);
    assert(offline.failed == 3 && offline.cached_sources == 2 && !offline.storage_error);
    Following following;
    Day week = calendar_monday(calendar_today());
    bool forecast = false, weekday = false;
    for (int offset = 0; offset <= 7; offset += 7) {
        assert(load_following(database, week + offset, &following) == SCHEDULE_OK && following.work_count == 3);
        for (size_t index = 0; index < following.airing_count; ++index) {
            const Airing *entry = &following.airings[index];
            const wchar_t *id = following.works[entry->work].id;
            forecast |= wcscmp(id, L"forecast") == 0 && entry->estimated && !entry->pending && entry->time[0];
            weekday |= wcscmp(id, L"weekday") == 0 && entry->pending && !entry->time[0];
        }
        free_following(&following);
    }
    assert(forecast && weekday);
    db = storage_read(database);
    assert(db && scalar(db, "SELECT count(*) FROM episode_schedules WHERE episode IN (1,4)") == 2);
    assert(scalar(db, "SELECT count(*) FROM episode_schedules WHERE episode=12") == 0);
    assert(scalar(db, "SELECT count(*) FROM playback_links") == 1);
    sqlite3_close(db);
    network.mode = THROTTLED;
    assert(sync_schedule(database, fake_request, &network, NULL).limited);
    unsigned before = network.ani_requests;
    assert(sync_schedule(database, fake_request, &network, NULL).limited && network.ani_requests == before);
    puts("Sync tests passed (history, paging rollback, disk cache, offline and rate limits).");

    wchar_t target_dir[PORTABLE_PATH_LENGTH], target_db[PORTABLE_PATH_LENGTH], path[PORTABLE_PATH_LENGTH];
    location(target_dir, argv[1], L"restored");
    location(target_db, target_dir, L"anidesk.db");
    const wchar_t *const backup_files[] = {L"following.anibackup", L"backlog.anibackup", L"archive.anibackup"};
    BackupResult result;
    for (int index = 0; index < 3; ++index) {
        location(path, argv[1], backup_files[index]);
        assert(backup_export(database, path, (BackupKind)index, &result));
        if (!backup_import(target_db, target_dir, path, &result)) fwprintf(stderr, L"%ls\n", result.message);
        assert(result.restored && result.kind == (BackupKind)index);
    }
    db = storage_read(target_db);
    assert(db && scalar(db, "SELECT count(*) FROM follow_records") == 3);
    assert(scalar(db, "SELECT count(*) FROM backlog_records WHERE watched_episode=3") == 1);
    assert(scalar(db, "SELECT count(*) FROM archive_records WHERE rating=9.5 AND instr(note,char(10))>0") == 1);
    assert(scalar(db, "SELECT count(*) FROM browser_watch_progress WHERE last_watched_episode=4 AND last_position_seconds=505.5") == 1);
    sqlite3_close(db);

    location(path, argv[1], L"invalid.anibackup");
    FILE *corrupt = _wfopen(path, L"wb");
    assert(corrupt && fputs("not-a-zip", corrupt) >= 0 && fclose(corrupt) == 0);
    assert(!backup_import(target_db, target_dir, path, &result));
    db = storage_read(target_db);
    assert(db && scalar(db, "SELECT count(*) FROM anime") == 4);
    sqlite3_close(db);
    puts("Backup tests passed (all 3 types, UTF-8 notes, rating, watch history and invalid archive preservation).");
    return 0;
}

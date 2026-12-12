#include "backup.h"
#include "storage.h"

#include <archive.h>
#include <archive_entry.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <wincrypt.h>

enum { ZIP_LIMIT = 200 * 1024 * 1024, EXPANDED_LIMIT = 250 * 1024 * 1024, ENTRY_LIMIT = 5000 };

typedef struct {
    char *name;
    char *bytes;
    size_t size;
    bool checked;
} BackupEntry;

typedef struct {
    BackupEntry *entries;
    size_t count;
} Contents;

static const wchar_t *const labels[] = {L"追更", L"补番", L"仓库"};
static const char *const keys[] = {"following", "backlog", "archive"};

static bool report_error(BackupResult *result, const wchar_t *message)
{
    wcsncpy(result->message, message, ARRAYSIZE(result->message) - 1);
    return false;
}

bool backup_kind(const wchar_t *name, BackupKind *kind)
{
    static const wchar_t *const names[] = {L"following", L"backlog", L"archive"};
    for (size_t index = 0; index < ARRAYSIZE(names); ++index) {
        if (wcscmp(name, names[index]) == 0) { *kind = (BackupKind)index; return true; }
    }
    return false;
}

static void dispose_contents(Contents *contents)
{
    for (size_t index = 0; index < contents->count; ++index) {
        free(contents->entries[index].name);
        free(contents->entries[index].bytes);
    }
    free(contents->entries);
}

static BackupEntry *find_entry(Contents *contents, const char *name)
{
    for (size_t index = 0; name && index < contents->count; ++index) {
        if (strcmp(contents->entries[index].name, name) == 0) return &contents->entries[index];
    }
    return NULL;
}

static bool safe_name(const char *name)
{
    if (!name || !*name || *name == '/' || strpbrk(name, "\\:")) return false;
    for (const char *part = name; *part;) {
        size_t length = strcspn(part, "/");
        if (!length || (length == 2 && part[0] == '.' && part[1] == '.')) return false;
        part += length;
        if (*part) ++part;
    }
    return true;
}

static bool read_archive(const wchar_t *file, Contents *contents)
{
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExW(file, GetFileExInfoStandard, &attributes) || attributes.nFileSizeHigh ||
        attributes.nFileSizeLow > ZIP_LIMIT || (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    struct archive *archive = archive_read_new();
    if (!archive) return false;
    bool success = archive_read_support_format_zip_seekable(archive) == ARCHIVE_OK &&
                   archive_read_open_filename_w(archive, file, 10240) == ARCHIVE_OK;
    contents->entries = success ? calloc(ENTRY_LIMIT, sizeof *contents->entries) : NULL;
    success = contents->entries != NULL;
    size_t expanded = 0;
    struct archive_entry *entry = NULL;
    int status = ARCHIVE_FATAL;
    while (success && (status = archive_read_next_header(archive, &entry)) == ARCHIVE_OK) {
        const char *name = archive_entry_pathname_utf8(entry);
        if (!name) name = archive_entry_pathname(entry);
        mode_t type = archive_entry_filetype(entry);
        int64_t size = archive_entry_size(entry);
        if (contents->count >= ENTRY_LIMIT || !safe_name(name) || find_entry(contents, name) ||
            (type != AE_IFREG && type != AE_IFDIR) || archive_entry_is_encrypted(entry) ||
            size < 0 || (uint64_t)size > EXPANDED_LIMIT - expanded) {
            success = false;
            break;
        }
        BackupEntry *item = &contents->entries[contents->count++];
        item->name = _strdup(name);
        item->size = (size_t)size;
        if (!item->name) { success = false; break; }
        if (type == AE_IFDIR) continue;
        item->bytes = malloc(item->size + 1);
        if (!item->bytes) { success = false; break; }
        size_t used = 0;
        while (used < item->size) {
            la_ssize_t got = archive_read_data(archive, item->bytes + used, item->size - used);
            if (got <= 0) break;
            used += (size_t)got;
        }
        char verify_extra;
        success = used == item->size && archive_read_data(archive, &verify_extra, 1) == 0;
        item->bytes[item->size] = 0;
        expanded += item->size;
    }
    int closed = archive_read_free(archive);
    return success && status == ARCHIVE_EOF && closed == ARCHIVE_OK;
}

static bool statement_with_json(sqlite3 *db, sqlite3_stmt **row, const char *sql, const char *document)
{
    return sqlite3_prepare_v2(db, sql, -1, row, NULL) == SQLITE_OK &&
           sqlite3_bind_text(*row, 1, document, -1, SQLITE_STATIC) == SQLITE_OK;
}

static bool check_json(sqlite3 *db, const char *sql, const char *document)
{
    sqlite3_stmt *row = NULL;
    bool success = statement_with_json(db, &row, sql, document) && sqlite3_step(row) == SQLITE_ROW && sqlite3_column_int(row, 0);
    sqlite3_finalize(row);
    return success;
}

static bool validate_manifest(sqlite3 *db, Contents *contents, const BackupEntry *entry, BackupKind *kind)
{
    if (!entry || !entry->bytes || memchr(entry->bytes, '\0', entry->size)) return false;
    wchar_t *utf8_check = storage_wide(entry->bytes);
    if (!utf8_check) return false;
    free(utf8_check);
    if (!check_json(db, "SELECT CASE WHEN json_valid(?1) THEN json_type(?1)='object'"
        " AND json_extract(?1,'$.schemaVersion')=1 AND json_type(?1,'$.records')='array'"
        " AND json_type(?1,'$.files')='object' AND json_type(?1,'$.checksum')='text' ELSE 0 END", entry->bytes)) return false;

    sqlite3_stmt *row = NULL;
    bool success = statement_with_json(db, &row, "SELECT json_extract(?1,'$.kind'), json_extract(?1,'$.checksum'),"
        " json_object('schemaVersion',json_extract(?1,'$.schemaVersion'),'kind',json_extract(?1,'$.kind'),"
        " 'appVersion',json_extract(?1,'$.appVersion'),'exportedAt',json_extract(?1,'$.exportedAt'),"
        " 'files',json_extract(?1,'$.files'),'records',json_extract(?1,'$.records'))", entry->bytes) && sqlite3_step(row) == SQLITE_ROW;
    if (success) {
        const char *name = (const char *)sqlite3_column_text(row, 0);
        const char *checksum = (const char *)sqlite3_column_text(row, 1);
        const void *canonical = sqlite3_column_text(row, 2);
        char digest[65];
        success = name && checksum && canonical && storage_sha256(canonical, (size_t)sqlite3_column_bytes(row, 2), digest) &&
                  strcmp(checksum, digest) == 0;
        if (success) {
            success = false;
            for (size_t index = 0; index < ARRAYSIZE(keys); ++index) {
                if (strcmp(name, keys[index]) == 0) { *kind = (BackupKind)index; success = true; break; }
            }
        }
    }
    sqlite3_finalize(row);
    row = NULL;
    if (success) success = statement_with_json(db, &row, "SELECT key,value,type FROM json_each(?1,'$.files')", entry->bytes);
    if (success) {
        int status;
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            const char *name = (const char *)sqlite3_column_text(row, 0);
            const char *expected = (const char *)sqlite3_column_text(row, 1);
            const char *type = (const char *)sqlite3_column_text(row, 2);
            BackupEntry *file = find_entry(contents, name);
            char digest[65];
            if (!file || !file->bytes || file == entry || file->checked || !expected || strcmp(type, "text") != 0 ||
                !storage_sha256(file->bytes, file->size, digest) || strcmp(digest, expected) != 0) {
                success = false;
                break;
            }
            file->checked = true;
        }
        success = success && status == SQLITE_DONE;
    }
    sqlite3_finalize(row);
    return success;
}

static char *cover_data(const BackupEntry *entry)
{
    const char *dot = strrchr(entry->name, '.');
    const char *mime = dot && _stricmp(dot, ".png") == 0 ? "data:image/png;base64," :
                       dot && _stricmp(dot, ".webp") == 0 ? "data:image/webp;base64," : "data:image/jpeg;base64,";
    DWORD size = 0;
    if (!CryptBinaryToStringA((const BYTE *)entry->bytes, (DWORD)entry->size, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                              NULL, &size)) return NULL;
    size_t prefix = strlen(mime);
    char *content = malloc(prefix + size);
    if (!content) return NULL;
    memcpy(content, mime, prefix);
    if (CryptBinaryToStringA((const BYTE *)entry->bytes, (DWORD)entry->size, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                             content + prefix, &size)) return content;
    free(content);
    return NULL;
}

static bool stage_record(sqlite3 *db, Contents *contents, const char *record, BackupKind kind)
{
    const char structural[] = "SELECT json_type(?1)='object' AND json_type(?1,'$.anime')='object'"
        " AND coalesce(length(json_extract(?1,'$.anime.id')),0)>0 AND json_type(?1,'$.anime.id')='text'"
        " AND json_type(?1,'$.anime.titleCn')='text' AND json_type(?1,'$.anime.titleNative')='text'"
        " AND json_type(?1,'$.anime.seasonYear')='integer' AND json_type(?1,'$.anime.updatedAt')='text'"
        " AND json_extract(?1,'$.anime.season') IN ('WINTER','SPRING','SUMMER','FALL','UNKNOWN')"
        " AND json_extract(?1,'$.anime.status') IN ('unknown','airing','finished','upcoming')"
        " AND json_type(?1,'$.links')='array' AND NOT EXISTS(SELECT 1 FROM json_each(?1,'$.links') l"
        " WHERE l.type<>'object' OR coalesce(json_type(l.value,'$.id'),'')<>'text'"
        " OR coalesce(json_type(l.value,'$.name'),'')<>'text' OR coalesce(json_type(l.value,'$.url'),'')<>'text'"
        " OR coalesce(json_type(l.value,'$.updatedAt'),'')<>'text')";
    if (!check_json(db, structural, record)) return false;
    const char *detail = kind == BACKUP_FOLLOWING
        ? "SELECT json_type(?1,'$.follow')='object' AND json_type(?1,'$.follow.createdAt')='text'"
          " AND json_type(?1,'$.follow.updatedAt')='text' AND json_type(?1,'$.schedules')='array'"
          " AND NOT EXISTS(SELECT 1 FROM json_each(?1,'$.schedules') s WHERE s.type<>'object'"
          " OR coalesce(json_type(s.value,'$.id'),'')<>'text' OR coalesce(json_type(s.value,'$.episode'),'')<>'integer'"
          " OR coalesce(json_type(s.value,'$.airAt'),'')<>'text' OR coalesce(json_type(s.value,'$.syncedAt'),'')<>'text'"
          " OR coalesce(json_extract(s.value,'$.source'),'') NOT IN ('anilist','manual','estimated'))"
        : kind == BACKUP_BACKLOG
        ? "SELECT json_type(?1,'$.backlog')='object' AND json_type(?1,'$.backlog.watchedEpisode')='integer'"
          " AND json_extract(?1,'$.backlog.watchedEpisode') BETWEEN 0 AND 100000"
        : "SELECT json_type(?1,'$.archive')='object' AND json_type(?1,'$.archive.finishedAt')='text'"
          " AND json_type(?1,'$.archive.updatedAt')='text' AND (json_extract(?1,'$.archive.rating') IS NULL"
          " OR (json_type(?1,'$.archive.rating') IN ('integer','real') AND json_extract(?1,'$.archive.rating') BETWEEN 0 AND 10"
          " AND round(json_extract(?1,'$.archive.rating'),1)=json_extract(?1,'$.archive.rating')))";
    if (!check_json(db, detail, record)) return false;
    if (kind != BACKUP_ARCHIVE) {
        const char *path = kind == BACKUP_FOLLOWING ? "$.browserWatch" : "$.backlog";
        char *watch_check = sqlite3_mprintf("WITH item AS (SELECT ?1 -> %Q AS value)"
            " SELECT value IS NULL OR (json_type(value)='object' AND (coalesce(json_extract(value,'$.lastWatchedUrl'),'')='' OR ("
            " json_type(value,'$.lastWatchedUrl')='text' AND json_type(value,'$.lastWatchedEpisode')='integer'"
            " AND json_extract(value,'$.lastWatchedEpisode') BETWEEN 1 AND 100000"
            " AND json_type(value,'$.lastWatchedAt')='text' AND julianday(json_extract(value,'$.lastWatchedAt')) IS NOT NULL"
            " AND (json_type(value,'$.lastPositionSeconds') IS NULL OR (json_type(value,'$.lastPositionSeconds') IN ('integer','real')"
            " AND json_extract(value,'$.lastPositionSeconds')>=0))"
            " AND (json_type(value,'$.lastWatchCompleted') IS NULL OR json_type(value,'$.lastWatchCompleted') IN ('true','false'))"
            " AND (json_type(value,'$.watchedEpisode') IS NULL OR (json_type(value,'$.watchedEpisode')='integer'"
            " AND json_extract(value,'$.watchedEpisode') BETWEEN 0 AND 100000))))) FROM item", path);
        bool valid = watch_check && check_json(db, watch_check, record);
        sqlite3_free(watch_check);
        if (!valid) return false;
    }
    sqlite3_stmt *row = NULL;
    char *cover = NULL;
    const char selection[] = "SELECT json_extract(?1,'$.coverFile'), json_extract(?1,'$.anime.coverData')";
    bool success = statement_with_json(db, &row, selection, record) && sqlite3_step(row) == SQLITE_ROW;
    if (success) {
        const char *filename = (const char *)sqlite3_column_text(row, 0);
        const char *inline_cover = (const char *)sqlite3_column_text(row, 1);
        if (filename && *filename) {
            BackupEntry *image = find_entry(contents, filename);
            cover = image && image->checked ? cover_data(image) : NULL;
            success = cover != NULL;
        } else if (inline_cover && strncmp(inline_cover, "data:image/", 11) == 0) {
            cover = _strdup(inline_cover);
            success = cover != NULL;
        }
    }
    sqlite3_finalize(row);
    row = NULL;
    if (success) success = storage_exec(db, "DELETE FROM c_restore") &&
        statement_with_json(db, &row, "INSERT INTO c_restore(record,cover) VALUES(?1,?2)", record) &&
        sqlite3_bind_text(row, 2, cover, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_DONE;
    sqlite3_finalize(row);
    free(cover);
    return success;
}

static bool restore_work(sqlite3 *db)
{
    const char sql[] =
        "UPDATE c_restore SET target=COALESCE((SELECT id FROM anime a WHERE"
        " a.bgm_id=json_extract(record,'$.anime.bgmId') OR a.anilist_id=json_extract(record,'$.anime.anilistId')"
        " OR a.id=json_extract(record,'$.anime.id') ORDER BY CASE WHEN a.bgm_id=json_extract(record,'$.anime.bgmId') THEN 0"
        " WHEN a.anilist_id=json_extract(record,'$.anime.anilistId') THEN 1 ELSE 2 END LIMIT 1),json_extract(record,'$.anime.id'));"
        " INSERT INTO anime(id,bgm_id,anilist_id,title_cn,title_native,summary,cover_url,cover_data,season_year,season,start_date,status,updated_at)"
        " SELECT target,json_extract(record,'$.anime.bgmId'),json_extract(record,'$.anime.anilistId'),"
        " json_extract(record,'$.anime.titleCn'),json_extract(record,'$.anime.titleNative'),COALESCE(json_extract(record,'$.anime.summary'),''),"
        " COALESCE(json_extract(record,'$.anime.coverUrl'),''),COALESCE(cover,''),json_extract(record,'$.anime.seasonYear'),"
        " json_extract(record,'$.anime.season'),COALESCE(json_extract(record,'$.anime.startDate'),''),"
        " json_extract(record,'$.anime.status'),json_extract(record,'$.anime.updatedAt') FROM c_restore WHERE 1"
        " ON CONFLICT(id) DO UPDATE SET bgm_id=COALESCE(excluded.bgm_id,anime.bgm_id),"
        " anilist_id=COALESCE(excluded.anilist_id,anime.anilist_id),title_cn=excluded.title_cn,title_native=excluded.title_native,"
        " summary=COALESCE(NULLIF(excluded.summary,''),anime.summary),cover_url=COALESCE(NULLIF(excluded.cover_url,''),anime.cover_url),"
        " season_year=excluded.season_year,season=excluded.season,start_date=excluded.start_date,status=excluded.status,updated_at=excluded.updated_at"
        " WHERE excluded.updated_at>=anime.updated_at;"
        " UPDATE anime SET cover_data=(SELECT cover FROM c_restore) WHERE id=(SELECT target FROM c_restore)"
        " AND (SELECT cover FROM c_restore) IS NOT NULL;";
    return storage_exec(db, sql);
}

static bool restore_following(sqlite3 *db)
{
    const char sql[] =
        "INSERT INTO follow_records(anime_id,reminder_enabled,reminder_minutes,manual_air_at,last_reminded_schedule_id,snoozed_until,created_at,updated_at)"
        " SELECT target,COALESCE(json_extract(record,'$.follow.reminderEnabled'),1),json_extract(record,'$.follow.reminderMinutes'),"
        " json_extract(record,'$.follow.manualAirAt'),json_extract(record,'$.follow.lastRemindedScheduleId'),"
        " json_extract(record,'$.follow.snoozedUntil'),json_extract(record,'$.follow.createdAt'),json_extract(record,'$.follow.updatedAt')"
        " FROM c_restore WHERE 1 ON CONFLICT(anime_id) DO UPDATE SET reminder_enabled=excluded.reminder_enabled,"
        " reminder_minutes=excluded.reminder_minutes,manual_air_at=excluded.manual_air_at,"
        " last_reminded_schedule_id=excluded.last_reminded_schedule_id,snoozed_until=excluded.snoozed_until,"
        " created_at=excluded.created_at,updated_at=excluded.updated_at WHERE excluded.updated_at>=follow_records.updated_at;"
        " INSERT INTO episode_schedules(id,anime_id,episode,air_at,source,synced_at)"
        " SELECT CASE WHEN EXISTS(SELECT 1 FROM episode_schedules old WHERE old.id=json_extract(s.value,'$.id') AND old.anime_id<>r.target)"
        " THEN 'import:'||lower(hex(randomblob(16))) ELSE json_extract(s.value,'$.id') END, r.target,"
        " json_extract(s.value,'$.episode'),json_extract(s.value,'$.airAt'),json_extract(s.value,'$.source'),json_extract(s.value,'$.syncedAt')"
        " FROM c_restore r JOIN json_each(r.record,'$.schedules') s WHERE 1"
        " ON CONFLICT(anime_id,episode,source) DO UPDATE SET air_at=excluded.air_at,synced_at=excluded.synced_at"
        " WHERE excluded.synced_at>=episode_schedules.synced_at;"
        " INSERT INTO airing_metadata(anime_id,status,total_episodes,end_date,updated_at)"
        " SELECT target,COALESCE(json_extract(record,'$.airingInfo.status'),'UNKNOWN'),json_extract(record,'$.airingInfo.total_episodes'),"
        " COALESCE(json_extract(record,'$.airingInfo.end_date'),''),COALESCE(json_extract(record,'$.airingInfo.updated_at'),'')"
        " FROM c_restore WHERE json_type(record,'$.airingInfo')='object' ON CONFLICT(anime_id) DO UPDATE SET"
        " status=excluded.status,total_episodes=excluded.total_episodes,end_date=excluded.end_date,updated_at=excluded.updated_at"
        " WHERE excluded.updated_at>=airing_metadata.updated_at";
    return storage_exec(db, sql);
}

static bool restore_archive(sqlite3 *db)
{
    const char sql[] = "INSERT INTO archive_records(anime_id,finished_at,note,rating,source,updated_at)"
        " SELECT target,json_extract(record,'$.archive.finishedAt'),COALESCE(json_extract(record,'$.archive.note'),''),"
        " json_extract(record,'$.archive.rating'),'imported',json_extract(record,'$.archive.updatedAt') FROM c_restore WHERE 1"
        " ON CONFLICT(anime_id) DO UPDATE SET finished_at=excluded.finished_at,note=excluded.note,rating=excluded.rating,"
        " source=excluded.source,updated_at=excluded.updated_at WHERE excluded.updated_at>=archive_records.updated_at";
    if (!storage_exec(db, sql)) return false;
    return !sqlite3_changes(db) || storage_exec(db,
        "DELETE FROM follow_records WHERE anime_id=(SELECT target FROM c_restore);"
        "DELETE FROM backlog_records WHERE anime_id=(SELECT target FROM c_restore)");
}

static bool restore_backlog(sqlite3 *db)
{
    return storage_exec(db, "INSERT INTO backlog_records(anime_id,watched_episode,updated_at)"
        " SELECT target,json_extract(record,'$.backlog.watchedEpisode'),COALESCE(json_extract(record,'$.backlog.updatedAt'),'')"
        " FROM c_restore WHERE NOT EXISTS(SELECT 1 FROM archive_records WHERE anime_id=target)"
        " ON CONFLICT(anime_id) DO UPDATE SET watched_episode=excluded.watched_episode,updated_at=excluded.updated_at"
        " WHERE excluded.updated_at>=backlog_records.updated_at");
}

static bool restore_watch(sqlite3 *db, BackupKind kind)
{
    if (kind == BACKUP_ARCHIVE) return true;
    const char *section = kind == BACKUP_BACKLOG ? "$.backlog" : "$.browserWatch";
    char *sql = sqlite3_mprintf("WITH payload AS (SELECT target,record -> %Q AS watch FROM c_restore)"
        " INSERT INTO browser_watch_progress(anime_id,watched_episode,last_watched_url,last_watched_episode,last_watched_at,"
        " last_position_seconds,last_watch_completed,browser_completed_at)"
        " SELECT target,COALESCE(json_extract(watch,'$.watchedEpisode'),0),json_extract(watch,'$.lastWatchedUrl'),"
        " COALESCE(json_extract(watch,'$.lastWatchedEpisode'),0),COALESCE(json_extract(watch,'$.lastWatchedAt'),''),"
        " max(0,COALESCE(json_extract(watch,'$.lastPositionSeconds'),0)),COALESCE(json_extract(watch,'$.lastWatchCompleted'),1),''"
        " FROM payload WHERE length(json_extract(watch,'$.lastWatchedUrl'))>0"
        " AND (EXISTS(SELECT 1 FROM follow_records WHERE anime_id=target) OR EXISTS(SELECT 1 FROM backlog_records WHERE anime_id=target))"
        " ON CONFLICT(anime_id) DO UPDATE SET watched_episode=max(browser_watch_progress.watched_episode,excluded.watched_episode),"
        " last_watched_url=excluded.last_watched_url,last_watched_episode=excluded.last_watched_episode,last_watched_at=excluded.last_watched_at,"
        " last_position_seconds=excluded.last_position_seconds,last_watch_completed=excluded.last_watch_completed"
        " WHERE excluded.last_watched_at>=browser_watch_progress.last_watched_at", section);
    bool success = sql && storage_exec(db, sql);
    sqlite3_free(sql);
    return success;
}

static bool restore_links(sqlite3 *db)
{
    const char sql[] = "WITH incoming AS (SELECT target,value, json_extract(value,'$.url') AS url"
        " FROM c_restore JOIN json_each(record,'$.links'))"
        " INSERT INTO playback_links(id,anime_id,name,url,sort_order,is_default,updated_at)"
        " SELECT COALESCE((SELECT id FROM playback_links p WHERE p.anime_id=i.target AND p.url=i.url COLLATE NOCASE LIMIT 1),"
        " CASE WHEN EXISTS(SELECT 1 FROM playback_links p WHERE p.id=json_extract(i.value,'$.id'))"
        " THEN 'import:'||lower(hex(randomblob(16))) ELSE json_extract(i.value,'$.id') END),"
        " i.target,json_extract(i.value,'$.name'),COALESCE((SELECT p.url FROM playback_links p WHERE p.anime_id=i.target"
        " AND p.url=i.url COLLATE NOCASE LIMIT 1),i.url),COALESCE(json_extract(i.value,'$.sortOrder'),0),"
        " COALESCE(json_extract(i.value,'$.isDefault'),0),json_extract(i.value,'$.updatedAt') FROM incoming i WHERE 1"
        " ON CONFLICT(anime_id,url) DO UPDATE SET name=excluded.name,sort_order=excluded.sort_order,is_default=excluded.is_default,"
        " updated_at=excluded.updated_at WHERE excluded.updated_at>=playback_links.updated_at;"
        " UPDATE playback_links SET is_default=0 WHERE anime_id=(SELECT target FROM c_restore) AND is_default=1 AND id<>("
        " SELECT id FROM playback_links WHERE anime_id=(SELECT target FROM c_restore) AND is_default=1"
        " ORDER BY updated_at DESC,sort_order,id LIMIT 1)";
    return storage_exec(db, sql);
}

bool backup_import(const wchar_t *database, const wchar_t *directory, const wchar_t *file, BackupResult *result)
{
    *result = (BackupResult){0};
    Contents contents = {0};
    bool loaded = read_archive(file, &contents);
    sqlite3 *parser = NULL;
    if (!loaded || sqlite3_open(":memory:", &parser) != SQLITE_OK) {
        sqlite3_close(parser);
        dispose_contents(&contents);
        return report_error(result, L"备份不是可读取的 .anibackup ZIP，或文件超出限制");
    }
    BackupEntry *manifest = find_entry(&contents, "manifest.json");
    bool valid = validate_manifest(parser, &contents, manifest, &result->kind);
    sqlite3_close(parser);
    if (!valid) {
        dispose_contents(&contents);
        return report_error(result, L"备份版本、文件清单或 SHA-256 校验不匹配");
    }

    sqlite3 *db = storage_open(database);
    if (!db) {
        dispose_contents(&contents);
        return report_error(result, L"C 版数据副本无法打开或升级");
    }
    bool success = storage_exec(db, "BEGIN IMMEDIATE") && storage_snapshot(database, directory, L"import") &&
                   storage_exec(db, "CREATE TEMP TABLE c_restore(record TEXT NOT NULL,target TEXT,cover TEXT)");
    sqlite3_stmt *records = NULL;
    if (success) success = statement_with_json(db, &records,
        "SELECT value,type FROM json_each(?1,'$.records') ORDER BY CAST(key AS INTEGER)", manifest->bytes);
    unsigned restored = 0;
    int next = SQLITE_ERROR;
    while (success && (next = sqlite3_step(records)) == SQLITE_ROW) {
        const char *record = (const char *)sqlite3_column_text(records, 0);
        const char *type = (const char *)sqlite3_column_text(records, 1);
        success = type && strcmp(type, "object") == 0 && stage_record(db, &contents, record, result->kind) && restore_work(db);
        if (success) {
            success = (result->kind == BACKUP_FOLLOWING ? restore_following(db) :
                      result->kind == BACKUP_BACKLOG ? restore_backlog(db) : restore_archive(db)) &&
                      restore_watch(db, result->kind) && restore_links(db);
        }
        if (success) ++restored;
    }
    sqlite3_finalize(records);
    success = success && next == SQLITE_DONE && storage_exec(db, "COMMIT");
    if (!success) storage_exec(db, "ROLLBACK");
    sqlite3_close(db);
    dispose_contents(&contents);
    if (!success) return report_error(result, L"旧备份记录无效或导入未完成，C 版原有记录已保留");
    result->restored = restored;
    swprintf(result->message, ARRAYSIZE(result->message), L"已导入 %u 条%ls记录 · 操作前副本在数据目录的 backups 文件夹", restored, labels[result->kind]);
    return true;
}

#define ANIME_EXPORT "json_object('id',a.id,'bgmId',a.bgm_id,'anilistId',a.anilist_id,'titleCn',a.title_cn," \
    "'titleNative',a.title_native,'summary','','coverUrl',a.cover_url,'coverData',''," \
    "'seasonYear',a.season_year,'season',a.season,'startDate',a.start_date,'status',a.status,'updatedAt',a.updated_at)"
#define LINK_EXPORT "(SELECT json_group_array(json(item)) FROM (SELECT json_object('id',p.id,'animeId',p.anime_id," \
    "'name',p.name,'url',p.url,'sortOrder',p.sort_order,'isDefault',json(CASE WHEN p.is_default THEN 'true' ELSE 'false' END)," \
    "'updatedAt',p.updated_at) AS item FROM playback_links p WHERE p.anime_id=a.id ORDER BY p.sort_order,p.id))"
#define WATCH_EXPORT "'watchedEpisode',w.watched_episode,'lastWatchedUrl',w.last_watched_url,'lastWatchedEpisode',w.last_watched_episode," \
    "'lastWatchedAt',w.last_watched_at,'lastPositionSeconds',w.last_position_seconds," \
    "'lastWatchCompleted',json(CASE WHEN w.last_watch_completed THEN 'true' ELSE 'false' END)"

static char *make_manifest(sqlite3 *db, BackupKind kind)
{
    static const char *const queries[] = {
        "SELECT json_object('anime'," ANIME_EXPORT ",'follow',json_object('animeId',f.anime_id,'reminderEnabled',"
        " json(CASE WHEN f.reminder_enabled THEN 'true' ELSE 'false' END),'reminderMinutes',f.reminder_minutes,"
        " 'manualAirAt',f.manual_air_at,'lastRemindedScheduleId',f.last_reminded_schedule_id,'snoozedUntil',f.snoozed_until,"
        " 'createdAt',f.created_at,'updatedAt',f.updated_at),'airingInfo',(SELECT json_object('status',i.status,"
        " 'total_episodes',i.total_episodes,'end_date',i.end_date,'updated_at',i.updated_at) FROM airing_metadata i WHERE i.anime_id=a.id),"
        " 'schedules',(SELECT json_group_array(json(item)) FROM (SELECT json_object('id',s.id,'animeId',s.anime_id,"
        " 'episode',s.episode,'airAt',s.air_at,'source',s.source,'syncedAt',s.synced_at) AS item FROM episode_schedules s"
        " WHERE s.anime_id=a.id ORDER BY s.air_at,s.id)), 'links'," LINK_EXPORT ", 'coverFile',NULL,"
        " 'browserWatch',(SELECT json_object(" WATCH_EXPORT ") FROM browser_watch_progress w"
        " WHERE w.anime_id=a.id AND w.last_watched_url<>'')) AS item"
        " FROM anime a JOIN follow_records f ON f.anime_id=a.id ORDER BY a.id",
        "SELECT json_object('anime'," ANIME_EXPORT ",'backlog',json_object('watchedEpisode',b.watched_episode,"
        " 'updatedAt',b.updated_at,'lastWatchedUrl',COALESCE(w.last_watched_url,''),'lastWatchedEpisode',COALESCE(w.last_watched_episode,0),"
        " 'lastWatchedAt',COALESCE(w.last_watched_at,''),'lastPositionSeconds',COALESCE(w.last_position_seconds,0),"
        " 'lastWatchCompleted',json(CASE WHEN COALESCE(w.last_watch_completed,1) THEN 'true' ELSE 'false' END)),"
        " 'links'," LINK_EXPORT ",'coverFile',NULL) AS item FROM anime a JOIN backlog_records b ON b.anime_id=a.id"
        " LEFT JOIN browser_watch_progress w ON w.anime_id=a.id ORDER BY a.id",
        "SELECT json_object('anime'," ANIME_EXPORT ",'archive',json_object('animeId',r.anime_id,'finishedAt',r.finished_at,"
        " 'note',r.note,'rating',r.rating,'source',r.source,'updatedAt',r.updated_at),'links'," LINK_EXPORT ",'coverFile',NULL) AS item"
        " FROM anime a JOIN archive_records r ON r.anime_id=a.id ORDER BY a.id"
    };
    /* Older clients validate the compact payload in this exact key order. */
    char *sql = sqlite3_mprintf("SELECT json_object('schemaVersion',1,'kind',%Q,'appVersion','0.2-c',"
        " 'exportedAt',strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now'),'files',json('{}'),'records',"
        " (SELECT json_group_array(json(item)) FROM (%s)))", keys[kind], queries[kind]);
    sqlite3_stmt *row = NULL;
    char *manifest = NULL;
    if (sql && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW) {
        const char *payload = (const char *)sqlite3_column_text(row, 0);
        if (payload) {
            /* FOLLOWING v1 represents missing browserWatch as an absent key. */
            char *unsigned_json = kind == BACKUP_FOLLOWING
                ? sqlite3_mprintf("%s", payload) : NULL;
            sqlite3_stmt *clean = NULL;
            if (unsigned_json && statement_with_json(db, &clean,
                "SELECT json_set(?1,'$.records',(SELECT json_group_array(json(CASE WHEN json_type(value,'$.browserWatch')='null'"
                " THEN json_remove(value,'$.browserWatch') ELSE value END)) FROM json_each(?1,'$.records')))", unsigned_json) &&
                sqlite3_step(clean) == SQLITE_ROW) payload = (const char *)sqlite3_column_text(clean, 0);
            size_t size = payload ? strlen(payload) : 0;
            char digest[65];
            if (size && storage_sha256(payload, size, digest)) {
                manifest = sqlite3_mprintf("%.*s,\"checksum\":\"%s\"}", (int)size - 1, payload, digest);
            }
            sqlite3_finalize(clean);
            sqlite3_free(unsigned_json);
        }
    }
    sqlite3_finalize(row);
    sqlite3_free(sql);
    return manifest;
}

static bool write_zip(const wchar_t *file, const char *manifest)
{
    struct archive *archive = archive_write_new();
    if (!archive) return false;
    bool success = archive_write_set_format_zip(archive) == ARCHIVE_OK && archive_write_open_filename_w(archive, file) == ARCHIVE_OK;
    struct archive_entry *entry = success ? archive_entry_new() : NULL;
    if (!entry) success = false;
    if (success) {
        size_t size = strlen(manifest);
        archive_entry_set_pathname(entry, "manifest.json");
        archive_entry_set_size(entry, (la_int64_t)size);
        archive_entry_set_filetype(entry, AE_IFREG);
        archive_entry_set_perm(entry, 0644);
        success = archive_write_header(archive, entry) == ARCHIVE_OK &&
                  archive_write_data(archive, manifest, size) == (la_ssize_t)size;
    }
    if (entry) archive_entry_free(entry);
    int closed = archive_write_free(archive);
    return success && closed == ARCHIVE_OK;
}

bool backup_export(const wchar_t *database, const wchar_t *file, BackupKind kind, BackupResult *result)
{
    *result = (BackupResult){.kind = kind};
    const wchar_t *extension = wcsrchr(file, L'.');
    if (!extension || _wcsicmp(extension, L".anibackup") != 0) return report_error(result, L"请使用 .anibackup 文件名");
    sqlite3 *db = storage_open(database);
    if (!db) return report_error(result, L"无法打开 C 版数据副本");
    char *manifest = make_manifest(db, kind);
    sqlite3_close(db);
    if (!manifest) return report_error(result, L"无法生成备份清单");
    wchar_t pending[PORTABLE_PATH_LENGTH];
    int length = swprintf(pending, ARRAYSIZE(pending), L"%ls.%lu.%llu.tmp", file, GetCurrentProcessId(),
                          (unsigned long long)GetTickCount64());
    bool success = length > 0 && length < (int)ARRAYSIZE(pending);
    if (success) {
        WIN32_FILE_ATTRIBUTE_DATA attributes;
        success = write_zip(pending, manifest) && GetFileAttributesExW(pending, GetFileExInfoStandard, &attributes) &&
                  !attributes.nFileSizeHigh && attributes.nFileSizeLow <= ZIP_LIMIT &&
                  MoveFileExW(pending, file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!success) DeleteFileW(pending);
    }
    sqlite3_free(manifest);
    if (!success) return report_error(result, L"导出失败，未替换目标备份");
    swprintf(result->message, ARRAYSIZE(result->message), L"已导出%ls轻量备份", labels[kind]);
    return true;
}

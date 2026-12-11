#include "library.h"
#include "network.h"

#include <math.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wincrypt.h>

#define NOW "strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now')"
#define SUBJECT_COLUMNS "a.id,coalesce(nullif(a.title_cn,''),a.title_native),a.title_native,a.summary," \
    "a.cover_url,a.start_date,a.status,a.bgm_id,a.season_year,a.season,a.cover_data<>''"
#define LOCAL_CALENDAR_COLUMNS ",f.anime_id IS NOT NULL,r.anime_id IS NOT NULL," \
    "coalesce(strftime('%w',f.manual_air_at,'localtime')," \
    "(SELECT strftime('%w',e.air_at,'localtime') FROM episode_schedules e WHERE e.anime_id=a.id" \
    " AND unixepoch(e.air_at)>=unixepoch('now') ORDER BY unixepoch(e.air_at) LIMIT 1)," \
    "(SELECT strftime('%w',e.air_at,'localtime') FROM episode_schedules e WHERE e.anime_id=a.id" \
    " AND unixepoch(e.air_at) BETWEEN unixepoch('now','-14 days') AND unixepoch('now')" \
    " ORDER BY unixepoch(e.air_at) DESC LIMIT 1),-1)"

static const char *const quarters[] = {"WINTER", "SPRING", "SUMMER", "FALL"};
static const wchar_t *const quarter_labels[] = {L"冬季", L"春季", L"夏季", L"秋季"};

const char *quarter_name(Quarter quarter) { return quarters[quarter]; }
const wchar_t *quarter_label(Quarter quarter) { return quarter_labels[quarter]; }

static Quarter read_quarter(sqlite3_stmt *row, int column)
{
    const char *value = (const char *)sqlite3_column_text(row, column);
    for (size_t i = 0; value && i < ARRAYSIZE(quarters); ++i) {
        if (strcmp(quarters[i], value) == 0) return (Quarter)i;
    }
    return WINTER;
}

bool library_date(const wchar_t *text, SYSTEMTIME *date)
{
    if (!text || wcslen(text) != 10 || text[4] != L'-' || text[7] != L'-') return false;
    for (int i = 0; i < 10; ++i) {
        if (i != 4 && i != 7 && (text[i] < L'0' || text[i] > L'9')) return false;
    }
    unsigned year = (unsigned)wcstoul(text, NULL, 10);
    unsigned month = (unsigned)wcstoul(text + 5, NULL, 10);
    unsigned day = (unsigned)wcstoul(text + 8, NULL, 10);
    if (!year || !month || month > 12 || !day) return false;
    static const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned days_in_month = days[month - 1] + (month == 2 && !(year % 4) && (year % 100 || !(year % 400)));
    if (day > days_in_month) return false;
    if (date) *date = (SYSTEMTIME){.wYear = (WORD)year, .wMonth = (WORD)month, .wDay = (WORD)day};
    return true;
}

bool library_contains(const wchar_t *text, const wchar_t *query)
{
    return !query || !*query || (text && FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE,
                                      text, -1, query, -1, NULL, NULL, NULL, 0) >= 0);
}

const char *library_image_type(const void *data, size_t length)
{
    if (length >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0) return "png";
    if (length >= 3 && memcmp(data, "\xff\xd8\xff", 3) == 0) return "jpeg";
    if (length >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp((const char *)data + 8, "WEBP", 4) == 0) return "webp";
    if (length >= 6 && (memcmp(data, "GIF89a", 6) == 0 || memcmp(data, "GIF87a", 6) == 0)) return "gif";
    return NULL;
}

const wchar_t *library_result_text(LibraryResult result)
{
    static const wchar_t *const messages[] = {
        L"已保存到 C 版本地", L"无法写入 C 版数据副本，请稍后重试", L"作品已不在当前列表中，请重新选择",
        L"这部作品已经在已看仓库中", L"看完日期应为有效的 YYYY-MM-DD", L"观看进度应为 0–100000 的整数",
        L"评分应为 0–10 分，最多一位小数", L"请输入作品名称", L"请输入有效的 HTTP/HTTPS 地址",
        L"封面必须是 15 MB 以内的 PNG、JPEG、WebP 或 GIF 图片"
    };
    return messages[result];
}

static wchar_t *column_text(sqlite3_stmt *row, int column)
{
    const char *value = (const char *)sqlite3_column_text(row, column);
    return storage_wide(value ? value : "");
}

void library_free_item(LibraryItem *entry)
{
    free(entry->id);
    free(entry->title);
    free(entry->original);
    free(entry->summary);
    free(entry->cover_url);
    free(entry->start);
    free(entry->status);
    free(entry->note);
    free(entry->finished);
    free(entry->resume);
    *entry = (LibraryItem){0};
}

bool library_append_item(LibraryItems *items, LibraryItem *entry)
{
    if (items->count == items->capacity) {
        size_t capacity = items->capacity ? items->capacity * 2 : 32;
        LibraryItem *grown = realloc(items->items, capacity * sizeof *grown);
        if (!grown) return false;
        items->items = grown;
        items->capacity = capacity;
    }
    items->items[items->count++] = *entry;
    *entry = (LibraryItem){0};
    return true;
}

void library_free_items(LibraryItems *items)
{
    for (size_t i = 0; i < items->count; ++i) library_free_item(&items->items[i]);
    free(items->items);
    *items = (LibraryItems){0};
}

void library_free_links(LibraryLinks *links)
{
    for (size_t i = 0; i < links->count; ++i) {
        free(links->items[i].id);
        free(links->items[i].name);
        free(links->items[i].url);
    }
    free(links->items);
    *links = (LibraryLinks){0};
}

static bool read_subject(sqlite3_stmt *row, LibraryItem *entry)
{
    *entry = (LibraryItem){
        .id = column_text(row, 0), .title = column_text(row, 1), .original = column_text(row, 2),
        .summary = column_text(row, 3), .cover_url = column_text(row, 4), .start = column_text(row, 5),
        .status = column_text(row, 6), .bangumi = sqlite3_column_int64(row, 7), .year = sqlite3_column_int(row, 8),
        .quarter = read_quarter(row, 9), .embedded = sqlite3_column_int(row, 10) != 0, .weekday = -1, .rating = -1
    };
    storage_cover_name((const char *)sqlite3_column_text(row, 4), entry->cover_key);
    return entry->id && entry->title && entry->original && entry->summary && entry->cover_url && entry->start && entry->status;
}

static void read_weekday(LibraryItem *entry, sqlite3_stmt *row)
{
    entry->followed = sqlite3_column_int(row, 11) != 0;
    entry->archived = sqlite3_column_int(row, 12) != 0;
    entry->weekday = sqlite3_column_int(row, 13);
    SYSTEMTIME start;
    if (entry->weekday < 0 && library_date(entry->start, &start) && start.wYear >= 1601) {
        entry->weekday = (int)calendar_parts(calendar_day(start)).wDayOfWeek;
        entry->weekday_estimated = true;
    }
}

bool library_read(const wchar_t *database, LibraryKind kind, int year, Quarter quarter, LibraryItems *result)
{
    const char *const reads[] = {
        "SELECT " SUBJECT_COLUMNS LOCAL_CALENDAR_COLUMNS " FROM anime a"
        " LEFT JOIN follow_records f ON a.id=f.anime_id LEFT JOIN archive_records r ON a.id=r.anime_id"
        " WHERE a.season_year=?1 AND a.season=?2 ORDER BY a.start_date,a.title_cn,a.id",
        "SELECT " SUBJECT_COLUMNS ",b.watched_episode,p.last_watched_url,p.last_watched_episode,p.last_position_seconds,p.last_watch_completed"
        " FROM backlog_records b JOIN anime a ON a.id=b.anime_id LEFT JOIN browser_watch_progress p ON p.anime_id=a.id"
        " ORDER BY b.updated_at DESC,a.title_cn,a.id",
        "SELECT " SUBJECT_COLUMNS ",r.finished_at,r.note,r.rating"
        " FROM archive_records r JOIN anime a ON a.id=r.anime_id ORDER BY r.finished_at DESC,a.id DESC"
    };
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    int state = db ? sqlite3_prepare_v2(db, reads[kind], -1, &row, NULL) : SQLITE_CANTOPEN;
    if (state == SQLITE_OK && kind == LIBRARY_SEASON) {
        sqlite3_bind_int(row, 1, year);
        sqlite3_bind_text(row, 2, quarter_name(quarter), -1, SQLITE_STATIC);
    }
    while (state == SQLITE_OK && (state = sqlite3_step(row)) == SQLITE_ROW) {
        LibraryItem entry;
        bool ok = read_subject(row, &entry);
        if (kind == LIBRARY_SEASON) read_weekday(&entry, row);
        else if (kind == LIBRARY_BACKLOG) {
            entry.episode = sqlite3_column_int(row, 11);
            entry.resume = column_text(row, 12);
            entry.resume_episode = sqlite3_column_int(row, 13);
            entry.seconds = sqlite3_column_int(row, 14);
            entry.complete = sqlite3_column_int(row, 15) != 0;
            ok = ok && entry.resume;
        } else {
            entry.finished = column_text(row, 11);
            entry.note = column_text(row, 12);
            if (sqlite3_column_type(row, 13) != SQLITE_NULL) entry.rating = sqlite3_column_double(row, 13);
            ok = ok && entry.finished && entry.note;
        }
        state = ok && library_append_item(result, &entry) ? SQLITE_OK : SQLITE_NOMEM;
        library_free_item(&entry);
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    if (state != SQLITE_DONE) library_free_items(result);
    return state == SQLITE_DONE;
}

bool library_search_local(const wchar_t *database, const wchar_t *query, LibraryItems *result)
{
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    const char sql[] = "SELECT " SUBJECT_COLUMNS " FROM anime a ORDER BY a.start_date DESC,a.title_cn";
    int state = db ? sqlite3_prepare_v2(db, sql, -1, &row, NULL) : SQLITE_CANTOPEN;
    while (state == SQLITE_OK && result->count < 30 && (state = sqlite3_step(row)) == SQLITE_ROW) {
        wchar_t *title = column_text(row, 1);
        wchar_t *original = column_text(row, 2);
        bool match = library_contains(title, query) || library_contains(original, query);
        free(title);
        free(original);
        state = SQLITE_OK;
        if (!match) continue;
        LibraryItem entry;
        state = read_subject(row, &entry) && library_append_item(result, &entry) ? SQLITE_OK : SQLITE_NOMEM;
        library_free_item(&entry);
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    return state == SQLITE_DONE || result->count == 30;
}

bool library_read_links(const wchar_t *database, const wchar_t *id, LibraryLinks *links)
{
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    char *key = storage_utf8(id);
    int state = key && db ? sqlite3_prepare_v2(db, "SELECT id,name,url,is_default FROM playback_links"
        " WHERE anime_id=?1 ORDER BY is_default DESC,sort_order,id", -1, &row, NULL) : SQLITE_CANTOPEN;
    if (state == SQLITE_OK) state = sqlite3_bind_text(row, 1, key, -1, SQLITE_STATIC);
    size_t capacity = 0;
    while (state == SQLITE_OK && (state = sqlite3_step(row)) == SQLITE_ROW) {
        if (links->count == capacity) {
            capacity = capacity ? capacity * 2 : 4;
            LibraryLink *grown = realloc(links->items, capacity * sizeof *grown);
            if (!grown) { state = SQLITE_NOMEM; break; }
            links->items = grown;
        }
        LibraryLink *item = &links->items[links->count++];
        *item = (LibraryLink){column_text(row, 0), column_text(row, 1), column_text(row, 2), sqlite3_column_int(row, 3) != 0};
        state = item->id && item->name && item->url ? SQLITE_OK : SQLITE_NOMEM;
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    free(key);
    if (state != SQLITE_DONE) library_free_links(links);
    return state == SQLITE_DONE;
}

static bool run(sqlite3 *db, char *statement)
{
    bool ok = statement && storage_exec(db, statement);
    sqlite3_free(statement);
    return ok;
}

static bool read_id(sqlite3 *db, const char *sql, sqlite3_int64 number, char **id)
{
    sqlite3_stmt *row = NULL;
    int state = sqlite3_prepare_v2(db, sql, -1, &row, NULL);
    if (state == SQLITE_OK) state = sqlite3_bind_int64(row, 1, number);
    if (state == SQLITE_OK) state = sqlite3_step(row);
    if (state == SQLITE_ROW) {
        const unsigned char *value = sqlite3_column_text(row, 0);
        *id = value ? _strdup((const char *)value) : NULL;
        if (!*id) state = SQLITE_NOMEM;
    }
    sqlite3_finalize(row);
    return state == SQLITE_ROW || state == SQLITE_DONE;
}

static bool write_subject(sqlite3 *db, const LibraryItem *item, const char *id, const char *cover)
{
    char *title = storage_utf8(item->title), *original = storage_utf8(item->original);
    char *summary = storage_utf8(item->summary), *cover_url = storage_utf8(item->cover_url);
    char *start = storage_utf8(item->start), *status = storage_utf8(item->status);
    bool ok = title && original && summary && cover_url && start && status && run(db, sqlite3_mprintf(
        "INSERT INTO anime(id,bgm_id,title_cn,title_native,summary,cover_url,cover_data,season_year,season,start_date,status,updated_at)"
        " VALUES(%Q,nullif(%lld,0),%Q,%Q,%Q,%Q,%Q,%d,%Q,%Q,%Q," NOW ")"
        " ON CONFLICT(id) DO UPDATE SET title_cn=excluded.title_cn,title_native=excluded.title_native,"
        " summary=excluded.summary,cover_url=coalesce(nullif(excluded.cover_url,''),anime.cover_url),"
        " season_year=excluded.season_year,season=excluded.season,start_date=excluded.start_date,"
        " status=excluded.status,updated_at=excluded.updated_at",
        id, (long long)item->bangumi, title, original, summary, cover_url, cover, item->year, quarter_name(item->quarter), start, status));
    free(title); free(original); free(summary); free(cover_url); free(start); free(status);
    return ok;
}

static bool write_remote(sqlite3 *db, const LibraryItem *item, char **id)
{
    if (item->bangumi <= 0 || !read_id(db, "SELECT id FROM anime WHERE bgm_id=?1", item->bangumi, id)) return false;
    if (!*id) *id = storage_utf8(item->id);
    return *id && write_subject(db, item, *id, "");
}

static bool finish(sqlite3 *db, bool ok)
{
    if (ok && storage_exec(db, "COMMIT")) return true;
    storage_exec(db, "ROLLBACK");
    return false;
}

bool library_cache_subjects(const wchar_t *database, const LibraryItems *items)
{
    sqlite3 *db = storage_open(database);
    if (!db) return false;
    bool ok = storage_exec(db, "BEGIN IMMEDIATE");
    for (size_t i = 0; ok && i < items->count; ++i) {
        char *id = NULL;
        ok = write_remote(db, &items->items[i], &id);
        free(id);
    }
    ok = finish(db, ok);
    sqlite3_close(db);
    return ok;
}

static bool new_id(char result[39])
{
    GUID guid;
    wchar_t wide[39];
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(&guid, wide, ARRAYSIZE(wide))) return false;
    for (size_t i = 0; i < 36; ++i) result[i] = (char)wide[i + 1];
    result[36] = 0;
    return true;
}

static char *encode_cover(const wchar_t *path)
{
    if (!path || !*path) return _strdup("");
    FILE *file = _wfopen(path, L"rb");
    if (!file) return NULL;
    const long limit = 15L * 1024 * 1024;
    long size = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    unsigned char *bytes = size > 0 && size <= limit ? malloc((size_t)size) : NULL;
    bool ok = bytes && fseek(file, 0, SEEK_SET) == 0 && fread(bytes, 1, (size_t)size, file) == (size_t)size;
    fclose(file);
    const char *type = ok ? library_image_type(bytes, (size_t)size) : NULL;
    DWORD needed = 0;
    DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    char *result = NULL;
    if (type && CryptBinaryToStringA(bytes, (DWORD)size, flags, NULL, &needed)) {
        result = malloc(30 + needed);
        if (result) {
            int prefix = snprintf(result, 30, "data:image/%s;base64,", type);
            if (!CryptBinaryToStringA(bytes, (DWORD)size, flags, result + prefix, &needed)) { free(result); result = NULL; }
        }
    }
    free(bytes);
    return result;
}

static LibraryResult manual_subject(sqlite3 *db, LibraryAction action, const LibraryEdit *edit, char **id)
{
    if (!edit->title || !*edit->title) return LIBRARY_INVALID_TITLE;
    char *cover = encode_cover(edit->cover_file);
    if (!cover) return LIBRARY_INVALID_COVER;
    SYSTEMTIME date;
    GetLocalTime(&date);
    if (action == WORK_ADD_ARCHIVE) library_date(edit->date, &date);
    LibraryItem item = {.title = (wchar_t *)edit->title, .original = (wchar_t *)(edit->original ? edit->original : L""),
        .summary = L"", .cover_url = L"", .start = L"", .status = action == WORK_ADD_ARCHIVE ? L"finished" : L"unknown",
        .year = action == WORK_ADD_ARCHIVE ? date.wYear : 0, .quarter = (Quarter)((date.wMonth - 1) / 3)};
    char guid[39];
    if (new_id(guid)) *id = _strdup(guid);
    bool ok = *id && write_subject(db, &item, *id, cover);
    free(cover);
    return ok ? LIBRARY_OK : LIBRARY_DATABASE_ERROR;
}

static bool archive_row(sqlite3 *db, const char *id, const char *date, const char *source)
{
    return run(db, sqlite3_mprintf("INSERT OR IGNORE INTO archive_records(anime_id,finished_at,note,source,updated_at)"
        " VALUES(%Q,%Q,'',%Q," NOW ");DELETE FROM follow_records WHERE anime_id=%Q;"
        " DELETE FROM backlog_records WHERE anime_id=%Q", id, date, source, id, id));
}

static bool follow_row(sqlite3 *db, const char *id)
{
    return run(db, sqlite3_mprintf("INSERT OR IGNORE INTO follow_records(anime_id,created_at,updated_at)"
        " VALUES(%Q," NOW "," NOW "); DELETE FROM archive_records WHERE anime_id=%Q", id, id));
}

static bool unfollow_row(sqlite3 *db, const char *id)
{
    /* The legacy trigger clears viewing history when the last follow is removed. */
    int triggers;
    if (sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, -1, &triggers) != SQLITE_OK ||
        sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, 0, NULL) != SQLITE_OK) return false;
    bool removed = run(db, sqlite3_mprintf("DELETE FROM follow_records WHERE anime_id=%Q", id));
    int restored = sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_TRIGGER, triggers, NULL);
    return removed && restored == SQLITE_OK;
}

static int record_exists(sqlite3 *db, const char *table, const char *id)
{
    sqlite3_stmt *row = NULL;
    char *sql = sqlite3_mprintf("SELECT 1 FROM %s WHERE %s=%Q", table, strcmp(table, "anime") == 0 ? "id" : "anime_id", id);
    int state = sql ? sqlite3_prepare_v2(db, sql, -1, &row, NULL) : SQLITE_NOMEM;
    sqlite3_free(sql);
    if (state == SQLITE_OK) state = sqlite3_step(row);
    sqlite3_finalize(row);
    return state == SQLITE_ROW ? 1 : state == SQLITE_DONE ? 0 : -1;
}

static LibraryResult change_link(sqlite3 *db, const char *owner, LibraryAction action, const LibraryEdit *edit)
{
    char *id = edit->link ? storage_utf8(edit->link) : NULL;
    char *url = edit->url ? storage_utf8(edit->url) : NULL;
    char *name = edit->name ? storage_utf8(edit->name) : NULL;
    bool ok = false;
    if (action == LINK_ADD && url && name) {
        char guid[39];
        if (new_id(guid)) ok = run(db, sqlite3_mprintf(
            "INSERT INTO playback_links(id,anime_id,name,url,sort_order,is_default,updated_at)"
            " SELECT %Q,%Q,%Q,%Q,coalesce(max(sort_order)+1,0),count(*)=0," NOW " FROM playback_links WHERE anime_id=%Q"
            " AND NOT EXISTS(SELECT 1 FROM playback_links WHERE anime_id=%Q AND url=%Q COLLATE NOCASE)"
            " HAVING NOT EXISTS(SELECT 1 FROM playback_links WHERE anime_id=%Q AND url=%Q COLLATE NOCASE);"
            " UPDATE playback_links SET name=%Q,updated_at=" NOW " WHERE anime_id=%Q AND url=%Q COLLATE NOCASE",
            guid, owner, *name ? name : url, url, owner, owner, url, owner, url, *name ? name : url, owner, url));
    } else if (id) {
        int exists = -1;
        sqlite3_stmt *row = NULL;
        char *sql = sqlite3_mprintf("SELECT 1 FROM playback_links WHERE anime_id=%Q AND id=%Q", owner, id);
        if (sql && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK) exists = sqlite3_step(row);
        sqlite3_finalize(row);
        sqlite3_free(sql);
        if (exists != SQLITE_ROW) {
            free(id); free(url); free(name);
            return exists == SQLITE_DONE ? LIBRARY_NOT_FOUND : LIBRARY_DATABASE_ERROR;
        }
        if (action == LINK_PREFER) ok = run(db, sqlite3_mprintf("UPDATE playback_links SET is_default=(id=%Q),"
            " updated_at=" NOW " WHERE anime_id=%Q AND is_default<>(id=%Q)", id, owner, id));
        if (action == LINK_DELETE) ok = run(db, sqlite3_mprintf("DELETE FROM playback_links WHERE anime_id=%Q AND id=%Q", owner, id));
        if (action == LINK_MOVE) ok = run(db, sqlite3_mprintf(
            "WITH ordered AS MATERIALIZED (SELECT id,row_number() OVER(ORDER BY sort_order,id) n FROM playback_links WHERE anime_id=%Q),"
            " chosen AS (SELECT n FROM ordered WHERE id=%Q)"
            " UPDATE playback_links AS l SET sort_order=(SELECT CASE WHEN n=(SELECT n FROM chosen) THEN max(1,n-1)"
            " WHEN n=(SELECT n-1 FROM chosen) THEN n+1 ELSE n END FROM ordered WHERE id=l.id),"
            " updated_at=" NOW " WHERE anime_id=%Q", owner, id, owner));
    }
    if (ok) ok = run(db, sqlite3_mprintf("UPDATE playback_links SET is_default=1,updated_at=" NOW
        " WHERE id=(SELECT id FROM playback_links WHERE anime_id=%Q ORDER BY sort_order,id LIMIT 1)"
        " AND NOT EXISTS(SELECT 1 FROM playback_links WHERE anime_id=%Q AND is_default=1)", owner, owner));
    free(id); free(url); free(name);
    return ok ? LIBRARY_OK : LIBRARY_DATABASE_ERROR;
}

static LibraryResult apply_edit(sqlite3 *db, const char *id, LibraryAction action, const LibraryEdit *edit)
{
    const char *table = "anime";
    if (action == WORK_PROGRESS || action == WORK_FINISH_BACKLOG || action == WORK_DELETE_BACKLOG || action >= LINK_ADD) table = "backlog_records";
    else if (action == WORK_FINISH_FOLLOWING) table = "follow_records";
    else if (action >= WORK_SAVE_DATE && action <= WORK_DELETE_ARCHIVE) table = "archive_records";
    int exists = record_exists(db, table, id);
    if (!exists && action >= LINK_ADD) exists = record_exists(db, "follow_records", id);
    if (exists != 1) return exists == 0 ? LIBRARY_NOT_FOUND : LIBRARY_DATABASE_ERROR;
    if (action >= LINK_ADD) return change_link(db, id, action, edit);
    if (action == WORK_ADD_BACKLOG || action == WORK_ADD_ARCHIVE) {
        exists = record_exists(db, "archive_records", id);
        if (exists != 0) return exists == 1 ? LIBRARY_ALREADY_ARCHIVED : LIBRARY_DATABASE_ERROR;
    }
    char *date = edit->date ? storage_utf8(edit->date) : NULL;
    char *note = edit->note ? storage_utf8(edit->note) : NULL;
    bool ok = false;
    switch (action) {
    case WORK_FOLLOW:
    case WORK_RESTORE: ok = follow_row(db, id); break;
    case WORK_UNFOLLOW: ok = unfollow_row(db, id); break;
    case WORK_ADD_BACKLOG: ok = run(db, sqlite3_mprintf("INSERT OR IGNORE INTO backlog_records(anime_id,watched_episode,updated_at)"
        " VALUES(%Q,coalesce((SELECT watched_episode FROM browser_watch_progress WHERE anime_id=%Q),0)," NOW ")", id, id)); break;
    case WORK_ADD_ARCHIVE: ok = date && archive_row(db, id, date, edit->remote ? "searched" : "manual"); break;
    case WORK_PROGRESS: ok = run(db, sqlite3_mprintf("UPDATE backlog_records SET watched_episode=%d,updated_at=" NOW
        " WHERE anime_id=%Q", edit->episode, id)); break;
    case WORK_FINISH_BACKLOG: ok = date && archive_row(db, id, date, "backlog"); break;
    case WORK_FINISH_FOLLOWING: ok = date && archive_row(db, id, date, "followed"); break;
    case WORK_DELETE_BACKLOG: ok = run(db, sqlite3_mprintf("DELETE FROM backlog_records WHERE anime_id=%Q", id)); break;
    case WORK_SAVE_DATE: ok = date && run(db, sqlite3_mprintf("UPDATE archive_records SET finished_at=%Q,updated_at=" NOW
        " WHERE anime_id=%Q", date, id)); break;
    case WORK_SAVE_NOTE: ok = date && note && run(db, sqlite3_mprintf("UPDATE archive_records SET finished_at=%Q,note=%Q,"
        " updated_at=" NOW " WHERE anime_id=%Q", date, note, id)); break;
    case WORK_SAVE_RATING:
        if (edit->rating < 0) ok = run(db, sqlite3_mprintf("UPDATE archive_records SET rating=NULL,updated_at=" NOW " WHERE anime_id=%Q", id));
        else ok = run(db, sqlite3_mprintf("UPDATE archive_records SET rating=%d/10.0,updated_at=" NOW " WHERE anime_id=%Q",
            (int)lround(edit->rating * 10), id));
        break;
    case WORK_DELETE_ARCHIVE: ok = run(db, sqlite3_mprintf("DELETE FROM archive_records WHERE anime_id=%Q", id)); break;
    default: break;
    }
    free(date); free(note);
    return ok ? LIBRARY_OK : LIBRARY_DATABASE_ERROR;
}

LibraryResult library_write(const wchar_t *database, LibraryAction action, const LibraryEdit *edit)
{
    if ((action == WORK_ADD_ARCHIVE || action == WORK_FINISH_BACKLOG || action == WORK_FINISH_FOLLOWING ||
         action == WORK_SAVE_DATE || action == WORK_SAVE_NOTE) &&
        !library_date(edit->date, NULL)) return LIBRARY_INVALID_DATE;
    if (action == WORK_PROGRESS && (edit->episode < 0 || edit->episode > 100000)) return LIBRARY_INVALID_PROGRESS;
    if (action == WORK_SAVE_RATING && (!isfinite(edit->rating) ||
        (edit->rating != -1 && (edit->rating < 0 || edit->rating > 10 || fabs(edit->rating*10 - round(edit->rating*10)) > 1e-8))))
        return LIBRARY_INVALID_RATING;
    if (action == LINK_ADD && !http_playback_url(edit->url)) return LIBRARY_INVALID_URL;
    sqlite3 *db = storage_open(database);
    if (!db) return LIBRARY_DATABASE_ERROR;
    LibraryResult result = storage_exec(db, "BEGIN IMMEDIATE") ? LIBRARY_OK : LIBRARY_DATABASE_ERROR;
    char *id = NULL;
    if (result == LIBRARY_OK) {
        if (edit->remote) result = write_remote(db, edit->remote, &id) ? LIBRARY_OK : LIBRARY_DATABASE_ERROR;
        else if (edit->id) id = storage_utf8(edit->id);
        else if (action == WORK_ADD_ARCHIVE || action == WORK_ADD_BACKLOG) result = manual_subject(db, action, edit, &id);
        if (result == LIBRARY_OK) result = id ? apply_edit(db, id, action, edit) : LIBRARY_NOT_FOUND;
    }
    bool committed = finish(db, result == LIBRARY_OK);
    sqlite3_close(db);
    free(id);
    return result == LIBRARY_OK && !committed ? LIBRARY_DATABASE_ERROR : result;
}

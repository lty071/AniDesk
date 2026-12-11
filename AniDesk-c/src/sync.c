#include "sync.h"
#include "storage.h"
#include "network.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wctype.h>

static const wchar_t anilist_url[] = L"https://graphql.anilist.co";
static const wchar_t calendar_url[] = L"https://api.bgm.tv/calendar";
static const wchar_t broadcasts_url[] = L"https://unpkg.com/bangumi-data@0.3/dist/data.json";

typedef struct {
    HttpClient http;
    ULONGLONG next_anilist;
} ScheduleNetwork;

static SyncResponse request_json(void *context, const wchar_t *url, const char *json)
{
    ScheduleNetwork *network = context;
    if (json && !http_cancelled(network->http.cancel)) {
        ULONGLONG now = GetTickCount64();
        if (network->next_anilist > now) Sleep((DWORD)(network->next_anilist - now));
        network->next_anilist = GetTickCount64() + 2100;
    }
    HttpResponse response = http_request(&network->http, url, json, (json ? 4 : 20) * 1024 * 1024);
    return (SyncResponse){response.status, response.retry_after, response.body};
}

static bool json_matches(sqlite3 *db, const char *sql, const char *json)
{
    sqlite3_stmt *row = NULL;
    bool valid = json && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK &&
                 sqlite3_bind_text(row, 1, json, -1, SQLITE_STATIC) == SQLITE_OK &&
                 sqlite3_step(row) == SQLITE_ROW && sqlite3_column_int(row, 0) != 0;
    sqlite3_finalize(row);
    return valid;
}

static bool prepare_document(sqlite3 *db, sqlite3_stmt **row, const char *sql, const char *json)
{
    return sqlite3_prepare_v2(db, sql, -1, row, NULL) == SQLITE_OK &&
           sqlite3_bind_text(*row, 1, json, -1, SQLITE_STATIC) == SQLITE_OK;
}

static bool apply_document(sqlite3 *db, const char *sql, const char *json)
{
    sqlite3_stmt *row = NULL;
    bool success = prepare_document(db, &row, sql, json) && sqlite3_step(row) == SQLITE_DONE;
    sqlite3_finalize(row);
    return success;
}

bool sync_cache_feed(sqlite3 *db, const char *source, const char *body, const char *updated_at)
{
    bool calendar = strcmp(source, "Bangumi") == 0;
    if (!calendar && strcmp(source, "bangumi-data") != 0) return false;
    const char *valid = calendar
        ? "SELECT CASE WHEN json_valid(?1) THEN json_type(?1)='array' AND json_array_length(?1)=7 AND"
          " NOT EXISTS(SELECT 1 FROM json_each(?1) g WHERE g.type<>'object' OR"
          " coalesce(json_extract(g.value,'$.weekday.id'),0) NOT BETWEEN 1 AND 7 OR"
          " coalesce(json_type(g.value,'$.items'),'')<>'array') ELSE 0 END"
        : "SELECT CASE WHEN json_valid(?1) THEN json_type(?1,'$.items')='array' AND json_array_length(?1,'$.items')>0 ELSE 0 END";
    if (!json_matches(db, valid, body)) return false;
    if (!storage_exec(db, "BEGIN IMMEDIATE")) return false;

    const char *entries = calendar
        ? "INSERT OR REPLACE INTO c_bangumi_days SELECT CAST(json_extract(i.value,'$.id') AS INTEGER),"
          " json_extract(g.value,'$.weekday.id') FROM json_each(?1) g JOIN json_each(g.value,'$.items') i"
          " WHERE i.type='object' AND json_type(i.value,'$.id')='integer' AND json_extract(i.value,'$.id')>0"
        : "WITH shows AS (SELECT value AS entry FROM json_each(?1,'$.items') WHERE type='object'),"
          " rules AS (SELECT CAST(json_extract(site.value,'$.id') AS INTEGER) AS bgm,"
          " json_extract(entry,'$.broadcast') AS rule, unixepoch(json_extract(entry,'$.end')) AS ends"
          " FROM shows JOIN json_each(entry,'$.sites') site WHERE site.type='object' AND json_extract(site.value,'$.site')='bangumi'),"
          " times AS (SELECT bgm, substr(rule,3,instr(substr(rule,3),'/')-1) AS instant,"
          " substr(rule,instr(substr(rule,3),'/')+3) AS recurrence, ends FROM rules WHERE substr(rule,1,2)='R/')"
          " INSERT OR REPLACE INTO c_broadcast_rules SELECT bgm, unixepoch(instant), recurrence, ends FROM times"
          " WHERE bgm>0 AND unixepoch(instant) IS NOT NULL AND recurrence IN ('P0D','P1D','P7D','P1M')";
    bool success = storage_exec(db, calendar ? "DELETE FROM c_bangumi_days" : "DELETE FROM c_broadcast_rules") &&
                   apply_document(db, entries, body) && sqlite3_changes(db) > 0;
    sqlite3_stmt *meta = NULL;
    if (success) {
        success = sqlite3_prepare_v2(db, "INSERT INTO c_schedule_cache(source,updated_at,payload)"
            " VALUES(?1,coalesce(?2,strftime('%Y-%m-%dT%H:%M:%fZ','now')),'{}')"
            " ON CONFLICT(source) DO UPDATE SET updated_at=excluded.updated_at", -1, &meta, NULL) == SQLITE_OK &&
            sqlite3_bind_text(meta, 1, source, -1, SQLITE_STATIC) == SQLITE_OK &&
            sqlite3_bind_text(meta, 2, updated_at, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(meta) == SQLITE_DONE;
    }
    sqlite3_finalize(meta);
    if (success && storage_exec(db, "COMMIT")) return true;
    storage_exec(db, "ROLLBACK");
    return false;
}

static bool cache_current(sqlite3 *db, const char *source, bool any_age)
{
    sqlite3_stmt *row = NULL;
    bool found = sqlite3_prepare_v2(db, "SELECT 1 FROM c_schedule_cache WHERE source=?1 AND"
        " (?2 OR unixepoch(updated_at)>unixepoch('now','-24 hours'))", -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text(row, 1, source, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_int(row, 2, any_age) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    sqlite3_finalize(row);
    return found;
}

SyncReport sync_schedule(const wchar_t *database, SyncRequest request, void *context, volatile LONG *cancel)
{
    return sync_schedule_for(database, NULL, request, context, cancel);
}

void sync_restore_cache_files(const wchar_t *database, const wchar_t *directory)
{
    sqlite3 *db = storage_open(database);
    if (!db) return;
    const char *sources[] = {"Bangumi", "bangumi-data"};
    for (size_t index = 0; index < ARRAYSIZE(sources); ++index) {
        if (cache_current(db, sources[index], true)) continue;
        wchar_t path[PORTABLE_PATH_LENGTH];
        wchar_t *name = storage_wide(sources[index]);
        int length = name ? swprintf(path, ARRAYSIZE(path), L"%ls\\schedule-cache\\%ls.json", directory, name) : 0;
        free(name);
        if (length <= 0 || length >= (int)ARRAYSIZE(path)) continue;
        FILE *file = _wfopen(path, L"rb");
        if (!file) continue;
        char *body = NULL;
        if (!fseek(file, 0, SEEK_END)) {
            long size = ftell(file);
            if (size > 0 && size <= 20 * 1024 * 1024 && !fseek(file, 0, SEEK_SET)) {
                body = malloc((size_t)size + 1);
                if (body && fread(body, 1, (size_t)size, file) == (size_t)size) body[size] = '\0';
                else { free(body); body = NULL; }
            }
        }
        fclose(file);
        if (!body) continue;
        sqlite3_stmt *row = NULL;
        if (prepare_document(db, &row, "SELECT json_extract(?1,'$.updated'), ?1 -> '$.data'"
            " WHERE json_valid(?1) AND unixepoch(json_extract(?1,'$.updated')) IS NOT NULL", body) &&
            sqlite3_step(row) == SQLITE_ROW && sqlite3_column_text(row, 1)) {
            sync_cache_feed(db, sources[index], (const char *)sqlite3_column_text(row, 1), (const char *)sqlite3_column_text(row, 0));
        }
        sqlite3_finalize(row);
        free(body);
    }
    sqlite3_close(db);
}

typedef struct {
    char *id;
    char *native;
    char *chinese;
    int anilist;
    int year;
    char season[8];
    sqlite3_int64 start;
    bool has_airing_info;
} SyncWork;

static void release_works(SyncWork *works, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        free(works[i].id);
        free(works[i].native);
        free(works[i].chinese);
    }
    free(works);
}

static bool read_works(sqlite3 *db, const wchar_t *only, SyncWork **works, size_t *count)
{
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(db,
        "SELECT a.id,a.title_native,a.title_cn,a.anilist_id,a.season_year,a.season,unixepoch(a.start_date),"
        " EXISTS(SELECT 1 FROM airing_metadata i WHERE i.anime_id=a.id)"
        " FROM follow_records f JOIN anime a ON a.id=f.anime_id WHERE (?1 IS NULL OR a.id=?1) ORDER BY a.id", -1, &row, NULL);
    char *key = only ? storage_utf8(only) : NULL;
    if (status == SQLITE_OK && only) status = key ? sqlite3_bind_text(row, 1, key, -1, SQLITE_TRANSIENT) : SQLITE_NOMEM;
    free(key);
    size_t limit = 0;
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            if (*count == limit) {
                limit = limit ? 2 * limit : 16;
                SyncWork *next = realloc(*works, limit * sizeof **works);
                if (!next) { status = SQLITE_NOMEM; break; }
                *works = next;
            }
            SyncWork *work = &(*works)[(*count)++];
            *work = (SyncWork){ .anilist = sqlite3_column_int(row, 3), .year = sqlite3_column_int(row, 4),
                               .start = sqlite3_column_int64(row, 6), .has_airing_info = sqlite3_column_int(row, 7) != 0 };
            work->id = _strdup((const char *)sqlite3_column_text(row, 0));
            work->native = _strdup((const char *)sqlite3_column_text(row, 1));
            work->chinese = _strdup((const char *)sqlite3_column_text(row, 2));
            snprintf(work->season, sizeof work->season, "%s", sqlite3_column_text(row, 5));
            if (!work->id || !work->native || !work->chinese) { status = SQLITE_NOMEM; break; }
        }
    }
    sqlite3_finalize(row);
    return status == SQLITE_DONE;
}

static bool graphql_valid(sqlite3 *db, const char *body)
{
    return json_matches(db, "SELECT CASE WHEN json_valid(?1) THEN json_type(?1,'$.data')='object'"
        " AND (json_type(?1,'$.errors') IS NULL OR json_array_length(?1,'$.errors')=0) ELSE 0 END", body);
}

static wchar_t *normalized_title(const char *utf8)
{
    wchar_t *input = utf8 ? storage_wide(utf8) : NULL;
    if (!input) return NULL;
    int length = NormalizeString(NormalizationKC, input, -1, NULL, 0);
    wchar_t *normalized = length > 0 ? malloc((size_t)length * sizeof *normalized) : NULL;
    if (normalized && NormalizeString(NormalizationKC, input, -1, normalized, length) <= 0) {
        free(normalized);
        normalized = NULL;
    }
    if (normalized) free(input);
    else normalized = input;
    wchar_t *result = normalized;
    for (wchar_t *read = normalized; *read; ++read) {
        WORD type = 0;
        GetStringTypeW(CT_CTYPE1, read, 1, &type);
        if (!(type & (C1_SPACE | C1_PUNCT | C1_CNTRL))) *result++ = *read;
    }
    *result = 0;
    return normalized;
}

static int pick_match(sqlite3 *db, const SyncWork *work, const char *body)
{
    wchar_t *native = normalized_title(work->native);
    wchar_t *chinese = normalized_title(work->chinese);
    sqlite3_stmt *row = NULL;
    int best = 0, best_score = 0;
    bool tied = false;
    const char sql[] = "SELECT json_extract(value,'$.id'),json_extract(value,'$.title.native'),"
        " json_extract(value,'$.title.romaji'),json_extract(value,'$.title.english'),"
        " json_extract(value,'$.seasonYear'),json_extract(value,'$.season'),"
        " unixepoch(printf('%04d-%02d-%02d',json_extract(value,'$.startDate.year'),"
        " json_extract(value,'$.startDate.month'),json_extract(value,'$.startDate.day')))"
        " FROM json_each(?1,'$.data.Page.media') WHERE type='object' AND json_type(value,'$.id')='integer'";
    if (prepare_document(db, &row, sql, body)) {
        while (sqlite3_step(row) == SQLITE_ROW) {
            bool title_match = false;
            for (int i = 1; i <= 3 && !title_match; ++i) {
                wchar_t *candidate = normalized_title((const char *)sqlite3_column_text(row, i));
                title_match = candidate && *candidate && ((native && _wcsicmp(native, candidate) == 0) ||
                                                            (chinese && _wcsicmp(chinese, candidate) == 0));
                free(candidate);
            }
            if (!title_match) continue;
            int score = 70;
            sqlite3_int64 date = sqlite3_column_int64(row, 6);
            if (date && work->start && llabs(date - work->start) <= 7 * 86400) score += 20;
            const char *season = (const char *)sqlite3_column_text(row, 5);
            if (work->year > 0 && sqlite3_column_int(row, 4) == work->year && season && _stricmp(work->season, season) == 0) score += 10;
            int id = sqlite3_column_int(row, 0);
            if (id <= 0 || score < 80) continue;
            if (score > best_score) { best = id; best_score = score; tied = false; }
            else if (score == best_score && id != best) tied = true;
        }
    }
    sqlite3_finalize(row);
    free(native);
    free(chinese);
    return tied ? 0 : best;
}

static char *candidate_body(sqlite3 *db, const SyncWork *work)
{
    static const char query[] = "query Candidates($search:String!,$year:Int){Page(page:1,perPage:10){"
        "media(type:ANIME,search:$search,seasonYear:$year,sort:SEARCH_MATCH){id title{native romaji english}"
        " seasonYear season startDate{year month day}}}}";
    const char *title = *work->native ? work->native : work->chinese;
    if (!*title || strlen(title) > 1024) return NULL;
    sqlite3_stmt *row = NULL;
    char *body = NULL;
    if (sqlite3_prepare_v2(db, "SELECT json_object('query',?1,'variables',json_object('search',?2,'year',nullif(?3,0)))",
                           -1, &row, NULL) == SQLITE_OK && sqlite3_bind_text(row, 1, query, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_bind_text(row, 2, title, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_bind_int(row, 3, work->year) == SQLITE_OK &&
        sqlite3_step(row) == SQLITE_ROW) body = sqlite3_mprintf("%s", sqlite3_column_text(row, 0));
    sqlite3_finalize(row);
    return body;
}

static char *schedule_body(int id, sqlite3_int64 since, int page)
{
    return sqlite3_mprintf("{\"query\":\"query Schedules($id:Int!,$since:Int!,$page:Int!){"
        "Media(id:$id,type:ANIME){id status episodes endDate{year month day}}"
        " Page(page:$page,perPage:50){pageInfo{hasNextPage} airingSchedules(mediaId:$id,airingAt_greater:$since,sort:TIME){episode airingAt}}}\","
        "\"variables\":{\"id\":%d,\"since\":%lld,\"page\":%d}}", id, (long long)since, page);
}

static void remember_throttle(sqlite3 *db, unsigned seconds)
{
    char *sql = sqlite3_mprintf("INSERT INTO c_sync_state VALUES('anilist_retry',unixepoch('now')+%u)"
                               " ON CONFLICT(key) DO UPDATE SET value=excluded.value", seconds < 60 ? 60 : seconds);
    if (sql) storage_exec(db, sql);
    sqlite3_free(sql);
}

static bool is_throttled(sqlite3 *db)
{
    sqlite3_stmt *row = NULL;
    bool limited = sqlite3_prepare_v2(db, "SELECT 1 FROM c_sync_state WHERE key='anilist_retry'"
                                         " AND CAST(value AS INTEGER)>unixepoch('now')", -1, &row, NULL) == SQLITE_OK &&
                   sqlite3_step(row) == SQLITE_ROW;
    sqlite3_finalize(row);
    return limited;
}

static bool accept_anilist_response(SyncResponse *response, sqlite3 *db, SyncReport *report, bool *stop_anilist)
{
    report->anilist_status = response->status;
    bool limited = response->status == 429 || (response->status == 200 &&
        json_matches(db, "SELECT CASE WHEN json_valid(?1) THEN json_extract(?1,'$.errors[0].status')=429 ELSE 0 END",
                     response->body));
    if (limited) {
        remember_throttle(db, response->retry_after);
        report->limited = true;
    }
    if (limited || response->status <= 0 || response->status >= 500) *stop_anilist = true;
    return response->status == 200 && graphql_valid(db, response->body);
}

static bool stage_page(sqlite3 *db, const char *json, bool *more)
{
    const char validate[] = "SELECT json_type(?1,'$.data.Page.airingSchedules')='array'"
        " AND json_type(?1,'$.data.Page.pageInfo.hasNextPage') IN ('true','false')"
        " AND NOT EXISTS(SELECT 1 FROM json_each(?1,'$.data.Page.airingSchedules') s"
        " WHERE s.type<>'object' OR coalesce(json_type(s.value,'$.episode'),'')<>'integer'"
        " OR json_extract(s.value,'$.episode') NOT BETWEEN 1 AND 100000"
        " OR coalesce(json_type(s.value,'$.airingAt'),'')<>'integer'"
        " OR json_extract(s.value,'$.airingAt') NOT BETWEEN 0 AND 253402300799)"
        " AND (NOT json_extract(?1,'$.data.Page.pageInfo.hasNextPage') OR json_array_length(?1,'$.data.Page.airingSchedules')>0)";
    if (!json_matches(db, validate, json)) return false;
    *more = json_matches(db, "SELECT json_extract(?1,'$.data.Page.pageInfo.hasNextPage')", json);
    return apply_document(db, "INSERT OR REPLACE INTO c_incoming SELECT json_extract(value,'$.episode'),"
                              " json_extract(value,'$.airingAt') FROM json_each(?1,'$.data.Page.airingSchedules')", json);
}

static bool commit_work(sqlite3 *db, const SyncWork *work, int id, const char *metadata)
{
    if (!storage_exec(db, "BEGIN IMMEDIATE")) return false;
    sqlite3_stmt *row = NULL;
    const char owner[] = "UPDATE anime SET anilist_id=?1 WHERE id=?2 AND (anilist_id IS NULL OR anilist_id=?1)"
        " AND EXISTS(SELECT 1 FROM follow_records WHERE anime_id=?2)";
    bool ok = sqlite3_prepare_v2(db, owner, -1, &row, NULL) == SQLITE_OK && sqlite3_bind_int(row, 1, id) == SQLITE_OK &&
        sqlite3_bind_text(row, 2, work->id, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_DONE && sqlite3_changes(db) == 1;
    sqlite3_finalize(row);
    char *sql = sqlite3_mprintf("INSERT INTO airing_metadata VALUES(%Q, json_extract(%Q,'$.data.Media.status'),"
        " json_extract(%Q,'$.data.Media.episodes'), coalesce(date(printf('%%04d-%%02d-%%02d',"
        " json_extract(%Q,'$.data.Media.endDate.year'),json_extract(%Q,'$.data.Media.endDate.month'),"
        " json_extract(%Q,'$.data.Media.endDate.day'))),''),strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now'))"
        " ON CONFLICT(anime_id) DO UPDATE SET status=excluded.status,total_episodes=excluded.total_episodes,"
        " end_date=excluded.end_date,updated_at=excluded.updated_at", work->id, metadata, metadata, metadata, metadata, metadata);
    if (ok) ok = sql && storage_exec(db, sql);
    sqlite3_free(sql);
    sql = sqlite3_mprintf("DELETE FROM episode_schedules WHERE anime_id=%Q AND source='anilist'"
        " AND unixepoch(air_at)>unixepoch('now') AND (EXISTS(SELECT 1 FROM c_incoming) OR"
        " EXISTS(SELECT 1 FROM airing_metadata WHERE anime_id=%Q AND status IN ('FINISHED','CANCELLED')));"
        " INSERT INTO episode_schedules SELECT printf('anilist:%%d:%%d:%%s',%d,episode,%Q),%Q,episode,"
        " strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ',epoch,'unixepoch'),'anilist',strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now')"
        " FROM c_incoming WHERE epoch<=unixepoch('now') OR NOT EXISTS(SELECT 1 FROM airing_metadata WHERE anime_id=%Q"
        " AND status IN ('FINISHED','CANCELLED')) ON CONFLICT(anime_id,episode,source) DO UPDATE"
        " SET air_at=excluded.air_at,synced_at=excluded.synced_at WHERE unixepoch(episode_schedules.air_at)>unixepoch('now')",
        work->id, work->id, id, work->id, work->id, work->id);
    if (ok) ok = sql && storage_exec(db, sql);
    sqlite3_free(sql);
    if (ok && storage_exec(db, "COMMIT")) return true;
    storage_exec(db, "ROLLBACK");
    return false;
}

static bool synchronize_work(sqlite3 *db, const SyncWork *work, SyncRequest request, void *context,
                             volatile LONG *cancel, SyncReport *report, bool *stop_anilist)
{
    int id = work->anilist;
    if (!id) {
        char *body = candidate_body(db, work);
        if (!body) { ++report->unmatched; return true; }
        SyncResponse response = request(context, anilist_url, body);
        sqlite3_free(body);
        bool valid = accept_anilist_response(&response, db, report, stop_anilist) &&
            json_matches(db, "SELECT json_type(?1,'$.data.Page.media')='array'", response.body);
        if (valid) id = pick_match(db, work, response.body);
        free(response.body);
        if (!valid) return false;
        if (!id) { ++report->unmatched; return true; }
    }
    if (!storage_exec(db, "DELETE FROM c_incoming")) return false;
    sqlite3_int64 since = work->has_airing_info ? (sqlite3_int64)time(NULL) - 3 * 86400 : work->start - 1;
    if (since < -1) since = -1;
    /* AniList GraphQL uses signed 32-bit Int for UNIX timestamps. */
    if (since > INT32_MAX) since = INT32_MAX;
    char *metadata = NULL;
    bool ready = false;
    for (int page = 1; page <= 100 && !http_cancelled(cancel); ++page) {
        char *body = schedule_body(id, since, page);
        if (!body) break;
        SyncResponse response = request(context, anilist_url, body);
        sqlite3_free(body);
        bool more = false;
        bool valid = accept_anilist_response(&response, db, report, stop_anilist) && stage_page(db, response.body, &more);
        if (valid && page == 1) {
            char *matching_media = sqlite3_mprintf("SELECT json_extract(?1,'$.data.Media.id')=%d"
                " AND json_type(?1,'$.data.Media.status')='text'", id);
            valid = matching_media && json_matches(db, matching_media, response.body);
            sqlite3_free(matching_media);
            if (valid) { metadata = response.body; response.body = NULL; }
        }
        free(response.body);
        if (!valid) break;
        if (!more) { ready = true; break; }
    }
    bool success = ready && metadata && !http_cancelled(cancel) && commit_work(db, work, id, metadata);
    free(metadata);
    if (success) ++report->updated;
    return success;
}

SyncReport sync_schedule_for(const wchar_t *database, const wchar_t *only, SyncRequest request, void *context, volatile LONG *cancel)
{
    SyncReport report = {0};
    sqlite3 *db = storage_open(database);
    if (!db) { report.storage_error = true; return report; }
    SyncWork *works = NULL;
    size_t count = 0;
    if (!read_works(db, only, &works, &count) || !storage_exec(db, "CREATE TEMP TABLE c_incoming(episode INTEGER PRIMARY KEY, epoch INTEGER NOT NULL)")) {
        report.storage_error = true;
        release_works(works, count);
        sqlite3_close(db);
        return report;
    }

    ScheduleNetwork network = {0};
    if (!request) {
        http_open(&network.http, cancel);
        request = request_json;
        context = &network;
    }
    bool stop_anilist = is_throttled(db);
    report.limited = stop_anilist;
    for (size_t index = 0; index < count && !http_cancelled(cancel); ++index) {
        if (stop_anilist || !synchronize_work(db, &works[index], request, context, cancel, &report, &stop_anilist)) ++report.failed;
    }
    const char *sources[] = {"Bangumi", "bangumi-data"};
    const wchar_t *urls[] = {calendar_url, broadcasts_url};
    for (size_t index = 0; count && index < ARRAYSIZE(sources) && !http_cancelled(cancel); ++index) {
        if (cache_current(db, sources[index], false)) {
            ++report.cached_sources;
            continue;
        }
        SyncResponse response = request(context, urls[index], NULL);
        if (index == 0) report.bangumi_status = response.status;
        else report.broadcasts_status = response.status;
        if (response.status == 200 && response.body && sync_cache_feed(db, sources[index], response.body, NULL)) ++report.refreshed_sources;
        else if (cache_current(db, sources[index], true)) ++report.cached_sources;
        free(response.body);
    }
    report.cancelled = http_cancelled(cancel);
    http_close(&network.http);
    release_works(works, count);
    sqlite3_close(db);
    return report;
}

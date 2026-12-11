#include "schedule.h"
#include "storage.h"

#include <stdbool.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include <winhttp.h>
#include <sqlite3.h>

#define FOLLOWED_TIMES                                                               \
    "WITH times AS ("                                                                 \
    "  SELECT anime_id, 0 AS episode, julianday(manual_air_at) AS instant,"            \
    "         1 AS manual, 0 AS estimated"                                            \
    "  FROM follow_records WHERE NULLIF(manual_air_at, '') IS NOT NULL"                \
    "  UNION ALL"                                                                    \
    "  SELECT e.anime_id, e.episode, julianday(e.air_at), 0, e.source = 'estimated'"    \
    "  FROM episode_schedules e JOIN follow_records f ON f.anime_id = e.anime_id"      \
    "  WHERE NULLIF(f.manual_air_at, '') IS NULL"                                     \
    ")"

static const char update_query[] = FOLLOWED_TIMES
    ", daily AS ("
    "  SELECT anime_id, episode, instant, manual, MIN(estimated) AS estimated"
    "  FROM times WHERE date(instant, 'localtime') = ?1"
    "  GROUP BY anime_id, episode, instant, manual"
    ")"
    " SELECT strftime('%H:%M', d.instant, 'localtime'),"
    "        COALESCE(NULLIF(a.title_cn, ''), NULLIF(a.title_native, ''), a.id),"
    "        d.episode, d.manual, d.estimated,"
    "        (SELECT p.url FROM playback_links p"
    "         WHERE p.anime_id = d.anime_id AND playback_url(p.url)"
    "         ORDER BY p.is_default DESC, p.sort_order, p.id LIMIT 1)"
    " FROM daily d JOIN anime a ON a.id = d.anime_id"
    " ORDER BY d.instant, d.anime_id, d.episode";

static char *snapshot_uri(const wchar_t *path)
{
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, NULL, 0, NULL, NULL);
    if (!length) return NULL;

    char *utf8 = malloc((size_t)length);
    if (!utf8) return NULL;
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, utf8, length, NULL, NULL)) {
        free(utf8);
        return NULL;
    }

    /* Keep normal read locking so the online writer's committed WAL is visible. */
    const char *prefix = path[0] == L'\\' ? "file://" : "file:///";
    const char options[] = "?mode=ro";
    char *uri = malloc(strlen(prefix) + (size_t)length * 3 + sizeof options);
    if (uri) {
        char *write = uri;
        memcpy(write, prefix, strlen(prefix));
        write += strlen(prefix);
        for (const unsigned char *read = (const unsigned char *)utf8; *read; ++read) {
            unsigned char value = *read;
            if (value == '%' || value == '#' || value == '?') {
                static const char hex[] = "0123456789ABCDEF";
                *write++ = '%';
                *write++ = hex[value >> 4];
                *write++ = hex[value & 15];
            } else {
                *write++ = value == '\\' ? '/' : (char)value;
            }
        }
        memcpy(write, options, sizeof options);
    }
    free(utf8);
    return uri;
}

static bool valid_playback_url(const wchar_t *url)
{
    if (!url) return false;
    if (_wcsnicmp(url, L"https://", 8) != 0 && _wcsnicmp(url, L"http://", 7) != 0) return false;
    for (const wchar_t *character = url; *character; ++character) {
        if (*character <= L' ' || *character == 127 || *character == L'\\') return false;
    }
    URL_COMPONENTS parts = {0};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = (DWORD)-1;
    return WinHttpCrackUrl(url, 0, 0, &parts) && parts.dwHostNameLength > 0;
}

static void is_playback_url(sqlite3_context *context, int argc, sqlite3_value **arguments)
{
    (void)argc;
    sqlite3_result_int(context, valid_playback_url(sqlite3_value_text16(arguments[0])));
}

static ScheduleStatus open_snapshot(const wchar_t *snapshot, sqlite3 **database)
{
    if (GetFileAttributesW(snapshot) == INVALID_FILE_ATTRIBUTES) {
        DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) return SCHEDULE_MISSING;
        return SCHEDULE_UNREADABLE;
    }
    char *uri = snapshot_uri(snapshot);
    if (!uri) return SCHEDULE_UNREADABLE;
    int status = sqlite3_open_v2(uri, database, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, NULL);
    free(uri);
    if (status == SQLITE_OK) {
        status = sqlite3_create_function_v2(*database, "playback_url", 1,
                    SQLITE_UTF16 | SQLITE_DETERMINISTIC | SQLITE_DIRECTONLY,
                    NULL, is_playback_url, NULL, NULL, NULL);
    }
    if (status == SQLITE_OK) return SCHEDULE_OK;
    sqlite3_close(*database);
    *database = NULL;
    return SCHEDULE_UNREADABLE;
}

static bool append_update(UpdateList *updates, size_t *capacity, sqlite3_stmt *row)
{
    if (updates->count == *capacity) {
        size_t next_capacity = *capacity ? *capacity * 2 : 16;
        Update *next = realloc(updates->items, next_capacity * sizeof *next);
        if (!next) return false;
        updates->items = next;
        *capacity = next_capacity;
    }

    Update item = {0};
    const wchar_t *time = sqlite3_column_text16(row, 0);
    const wchar_t *title = sqlite3_column_text16(row, 1);
    const wchar_t *url = sqlite3_column_text16(row, 5);
    if (!time || !title) return false;
    wcsncpy(item.time, time, (sizeof item.time / sizeof *item.time) - 1);
    item.title = _wcsdup(title);
    item.playback_url = url ? _wcsdup(url) : NULL;
    if (!item.title || (url && !item.playback_url)) {
        free(item.title);
        free(item.playback_url);
        return false;
    }
    item.episode = sqlite3_column_int(row, 2);
    item.manual = sqlite3_column_int(row, 3);
    item.estimated = sqlite3_column_int(row, 4);
    updates->items[updates->count++] = item;
    return true;
}

ScheduleStatus load_updates(const wchar_t *snapshot, const char *local_day, UpdateList *result)
{
    *result = (UpdateList){0};
    sqlite3 *database = NULL;
    sqlite3_stmt *query = NULL;
    ScheduleStatus opened = open_snapshot(snapshot, &database);
    if (opened != SCHEDULE_OK) return opened;
    int status = sqlite3_prepare_v2(database, update_query, -1, &query, NULL);
    if (status == SQLITE_OK) status = sqlite3_bind_text(query, 1, local_day, -1, SQLITE_STATIC);
    if (status == SQLITE_OK) {
        size_t capacity = 0;
        while ((status = sqlite3_step(query)) == SQLITE_ROW) {
            if (!append_update(result, &capacity, query)) {
                status = SQLITE_NOMEM;
                break;
            }
        }
    }
    sqlite3_finalize(query);
    sqlite3_close(database);
    if (status == SQLITE_DONE) return SCHEDULE_OK;
    free_updates(result);
    return SCHEDULE_UNREADABLE;
}

void free_updates(UpdateList *updates)
{
    for (size_t index = 0; index < updates->count; ++index) {
        free(updates->items[index].title);
        free(updates->items[index].playback_url);
    }
    free(updates->items);
    *updates = (UpdateList){0};
}

static const uint64_t ticks_per_day = UINT64_C(864000000000);

Day calendar_day(SYSTEMTIME date)
{
    date.wHour = date.wMinute = date.wSecond = date.wMilliseconds = 0;
    FILETIME file;
    if (!SystemTimeToFileTime(&date, &file)) return -1;
    ULARGE_INTEGER value = { .LowPart = file.dwLowDateTime, .HighPart = file.dwHighDateTime };
    return (Day)(value.QuadPart / ticks_per_day);
}

Day calendar_today(void)
{
    SYSTEMTIME local;
    GetLocalTime(&local);
    return calendar_day(local);
}

Day calendar_monday(Day day)
{
    return day - day % 7;
}

SYSTEMTIME calendar_parts(Day day)
{
    ULARGE_INTEGER value = { .QuadPart = (uint64_t)day * ticks_per_day };
    FILETIME file = { value.LowPart, value.HighPart };
    SYSTEMTIME parts = {0};
    FileTimeToSystemTime(&file, &parts);
    return parts;
}

static const char works_query[] = FOLLOWED_TIMES
    " SELECT a.id, COALESCE(NULLIF(a.title_cn,''), NULLIF(a.title_native,''), a.id),"
    "        a.summary, a.cover_url, a.anilist_id IS NOT NULL,"
    "        strftime('%m月%d日 %H:%M', (SELECT MIN(t.instant) FROM times t"
    "                 WHERE t.anime_id=a.id AND t.instant > julianday('now')), 'localtime'),"
    "        strftime('%w', COALESCE((SELECT MIN(t.instant) FROM times t WHERE t.anime_id=a.id"
    "                  AND t.instant > julianday('now')), (SELECT MAX(t.instant) FROM times t"
    "                  WHERE t.anime_id=a.id)), 'localtime'), strftime('%w', a.start_date),"
    "        a.cover_data LIKE 'data:image/%;base64,%'"
    " FROM follow_records f JOIN anime a ON f.anime_id = a.id"
    " ORDER BY a.title_cn, a.title_native, a.id";

static const char links_query[] =
    "SELECT p.anime_id, p.name, p.url, p.is_default FROM playback_links p"
    " JOIN follow_records f ON f.anime_id = p.anime_id"
    " WHERE playback_url(p.url) ORDER BY p.anime_id, p.is_default DESC, p.sort_order, p.id";

static const char week_query[] = FOLLOWED_TIMES
    ", daily AS ("
    "  SELECT anime_id, episode, instant, manual, MIN(estimated) AS estimated,"
    "         date(instant, 'localtime') AS local_date"
    "  FROM times WHERE date(instant, 'localtime') >= ?1 AND date(instant, 'localtime') < date(?1, '+7 days')"
    "  GROUP BY anime_id, episode, instant, manual"
    ") SELECT anime_id, episode, manual, estimated, instant <= julianday('now'),"
    "          strftime('%H:%M', instant, 'localtime'),"
    "          CAST(julianday(local_date) - julianday(?1) AS INTEGER)"
    "   FROM daily ORDER BY instant, anime_id, episode";

static void *reserve_array(void *array, size_t *capacity, size_t count, size_t element_size)
{
    if (count < *capacity) return array;
    size_t size = *capacity ? *capacity * 2 : 8;
    if (size < *capacity || size > SIZE_MAX / element_size) return NULL;
    void *next = realloc(array, size * element_size);
    if (next) *capacity = size;
    return next;
}

static wchar_t *copy_column(sqlite3_stmt *row, int column)
{
    const wchar_t *text = sqlite3_column_text16(row, column);
    return _wcsdup(text ? text : L"");
}

static int read_works(sqlite3 *database, Following *following)
{
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(database, works_query, -1, &row, NULL);
    size_t capacity = 0;
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            FollowedWork *works = reserve_array(following->works, &capacity, following->work_count, sizeof *works);
            if (!works) {
                status = SQLITE_NOMEM;
                break;
            }
            following->works = works;
            FollowedWork *work = &following->works[following->work_count++];
            *work = (FollowedWork){0};
            work->id = copy_column(row, 0);
            work->title = copy_column(row, 1);
            work->summary = copy_column(row, 2);
            if (!work->id || !work->title || !work->summary) {
                status = SQLITE_NOMEM;
                break;
            }
            storage_cover_name((const char *)sqlite3_column_text(row, 3), work->cover_key);
            work->matched = sqlite3_column_int(row, 4) != 0;
            const wchar_t *next = sqlite3_column_text16(row, 5);
            if (next) wcsncpy(work->next_time, next, ARRAYSIZE(work->next_time) - 1);
            work->weekday = -1;
            if (sqlite3_column_type(row, 6) != SQLITE_NULL) work->weekday = sqlite3_column_int(row, 6);
            else if (sqlite3_column_type(row, 7) != SQLITE_NULL) work->weekday = sqlite3_column_int(row, 7);
            work->embedded_cover = sqlite3_column_int(row, 8) != 0;
        }
    }
    sqlite3_finalize(row);
    return status;
}

static size_t find_work(const Following *following, const wchar_t *id)
{
    if (id) {
        for (size_t index = 0; index < following->work_count; ++index) {
            if (wcscmp(following->works[index].id, id) == 0) return index;
        }
    }
    return following->work_count;
}

static int read_links(sqlite3 *database, Following *following)
{
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(database, links_query, -1, &row, NULL);
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            size_t index = find_work(following, sqlite3_column_text16(row, 0));
            if (index == following->work_count) continue;
            FollowedWork *work = &following->works[index];
            PlaybackLink *links = reserve_array(work->links, &work->link_capacity, work->link_count, sizeof *links);
            if (!links) {
                status = SQLITE_NOMEM;
                break;
            }
            work->links = links;
            PlaybackLink *link = &work->links[work->link_count++];
            *link = (PlaybackLink){copy_column(row, 1), copy_column(row, 2), sqlite3_column_int(row, 3) != 0};
            if (!link->name || !link->url) {
                status = SQLITE_NOMEM;
                break;
            }
        }
    }
    sqlite3_finalize(row);
    return status;
}

static int read_week(sqlite3 *database, Day monday, Following *following)
{
    SYSTEMTIME date = calendar_parts(monday);
    char date_text[24];
    snprintf(date_text, sizeof date_text, "%04u-%02u-%02u",
             (unsigned)date.wYear, (unsigned)date.wMonth, (unsigned)date.wDay);
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(database, week_query, -1, &row, NULL);
    if (status == SQLITE_OK) status = sqlite3_bind_text(row, 1, date_text, -1, SQLITE_STATIC);
    size_t capacity = 0;
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            size_t index = find_work(following, sqlite3_column_text16(row, 0));
            const wchar_t *time = sqlite3_column_text16(row, 5);
            if (index == following->work_count || !time) continue;
            Airing *airings = reserve_array(following->airings, &capacity, following->airing_count, sizeof *airings);
            if (!airings) {
                status = SQLITE_NOMEM;
                break;
            }
            following->airings = airings;
            Airing *airing = &following->airings[following->airing_count++];
            *airing = (Airing){ .work = index, .day = monday + sqlite3_column_int(row, 6),
                .episode = sqlite3_column_int(row, 1), .manual = sqlite3_column_int(row, 2) != 0,
                .estimated = sqlite3_column_int(row, 3) != 0, .aired = sqlite3_column_int(row, 4) != 0 };
            wcsncpy(airing->time, time, ARRAYSIZE(airing->time) - 1);
        }
    }
    sqlite3_finalize(row);
    return status;
}

static int read_watch_progress(sqlite3 *database, Following *following)
{
    if (sqlite3_table_column_metadata(database, "main", "browser_watch_progress", "last_watched_url",
                                      NULL, NULL, NULL, NULL, NULL) != SQLITE_OK) return SQLITE_DONE;
    const char query[] = "SELECT w.anime_id, w.last_watched_url, w.last_watched_episode, w.watched_episode,"
                         " w.last_position_seconds, w.last_watch_completed FROM browser_watch_progress w"
                         " JOIN follow_records f ON f.anime_id = w.anime_id WHERE playback_url(w.last_watched_url)";
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(database, query, -1, &row, NULL);
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            size_t index = find_work(following, sqlite3_column_text16(row, 0));
            if (index == following->work_count) continue;
            FollowedWork *work = &following->works[index];
            work->resume_url = copy_column(row, 1);
            if (!work->resume_url) {
                status = SQLITE_NOMEM;
                break;
            }
            work->resume_episode = sqlite3_column_int(row, 2);
            work->watched_episode = sqlite3_column_int(row, 3);
            double seconds = sqlite3_column_double(row, 4);
            work->position_seconds = seconds >= 0 && seconds <= INT_MAX ? (int)seconds : 0;
            work->completed = sqlite3_column_int(row, 5) != 0;
        }
    }
    sqlite3_finalize(row);
    return status;
}

static bool has_cache(sqlite3 *db)
{
    sqlite3_stmt *row = NULL;
    bool found = sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_schema WHERE name='c_broadcast_rules'", -1, &row, NULL) == SQLITE_OK &&
                 sqlite3_step(row) == SQLITE_ROW;
    sqlite3_finalize(row);
    return found;
}

static SYSTEMTIME utc_parts(sqlite3_int64 seconds)
{
    SYSTEMTIME result = {0};
    if (seconds < -11644473600LL || seconds > 253402300799LL) return result;
    ULARGE_INTEGER ticks = { .QuadPart = (uint64_t)(seconds + 11644473600LL) * UINT64_C(10000000) };
    FILETIME file = { ticks.LowPart, ticks.HighPart };
    FileTimeToSystemTime(&file, &result);
    return result;
}

static sqlite3_int64 utc_epoch(SYSTEMTIME date)
{
    FILETIME file;
    if (!SystemTimeToFileTime(&date, &file)) return 0;
    ULARGE_INTEGER ticks = { .LowPart = file.dwLowDateTime, .HighPart = file.dwHighDateTime };
    return (sqlite3_int64)(ticks.QuadPart / UINT64_C(10000000)) - 11644473600LL;
}

static sqlite3_int64 local_midnight(Day day)
{
    SYSTEMTIME local = calendar_parts(day), utc;
    return TzSpecificLocalTimeToSystemTimeEx(NULL, &local, &utc) ? utc_epoch(utc) : utc_epoch(local);
}

static bool work_has_airing(const Following *following, size_t work, Day first, Day last)
{
    for (size_t index = 0; index < following->airing_count; ++index) {
        const Airing *entry = &following->airings[index];
        if (entry->work == work && entry->day >= first && entry->day <= last) return true;
    }
    return false;
}

static bool append_reference(Following *following, size_t *capacity, Airing airing)
{
    Airing *next = reserve_array(following->airings, capacity, following->airing_count, sizeof *next);
    if (!next) return false;
    following->airings = next;
    following->airings[following->airing_count++] = airing;
    return true;
}

static sqlite3_int64 monthly_time(SYSTEMTIME start, int offset)
{
    int month = (int)start.wMonth - 1 + offset;
    start.wYear = (WORD)(start.wYear + month / 12);
    start.wMonth = (WORD)(month % 12 + 1);
    while (start.wDay > 28 && !utc_epoch(start)) --start.wDay;
    return utc_epoch(start);
}

static int compare_airings(const void *first, const void *second)
{
    const Airing *a = first, *b = second;
    if (a->day != b->day) return a->day < b->day ? -1 : 1;
    if (a->pending != b->pending) return a->pending ? 1 : -1;
    int time_order = wcscmp(a->time, b->time);
    if (time_order) return time_order;
    if (a->work != b->work) return a->work < b->work ? -1 : 1;
    return (a->episode > b->episode) - (a->episode < b->episode);
}

static int read_references(sqlite3 *db, Day monday, Following *following)
{
    if (!has_cache(db)) return SQLITE_DONE;
    const char sql[] = "SELECT a.id,d.weekday,r.starts,r.recurrence,"
        " min(COALESCE(r.ends,r.starts+15552000,253402300799),"
        " COALESCE(unixepoch(i.end_date,'+1 day','-1 second'),253402300799),"
        " COALESCE((SELECT MIN(unixepoch(air_at)) FROM episode_schedules s WHERE s.anime_id=a.id"
        " AND s.source<>'estimated' AND s.episode=i.total_episodes),253402300799)),"
        " CASE WHEN i.end_date<>'' THEN unixepoch(i.end_date,'+1 day','-1 second') ELSE"
        " min(COALESCE(unixepoch(a.start_date,'+181 days'),253402300799),"
        " COALESCE((SELECT unixepoch(updated_at,'+35 days') FROM c_schedule_cache WHERE source='Bangumi'),0)) END,"
        " unixepoch(a.start_date) FROM follow_records f JOIN anime a ON a.id=f.anime_id"
        " LEFT JOIN c_bangumi_days d ON d.bgm_id=a.bgm_id LEFT JOIN c_broadcast_rules r ON r.bgm_id=a.bgm_id"
        " LEFT JOIN airing_metadata i ON i.anime_id=a.id WHERE (d.weekday IS NOT NULL OR r.starts IS NOT NULL)"
        " AND nullif(f.manual_air_at,'') IS NULL AND COALESCE(i.status,'') NOT IN ('FINISHED','CANCELLED')"
        " AND NOT EXISTS(SELECT 1 FROM episode_schedules s WHERE s.anime_id=a.id"
        " AND s.source<>'estimated' AND unixepoch(s.air_at)>unixepoch('now'))";
    sqlite3_stmt *row = NULL;
    int status = sqlite3_prepare_v2(db, sql, -1, &row, NULL);
    size_t capacity = following->airing_count;
    sqlite3_int64 now = (sqlite3_int64)time(NULL);
    sqlite3_int64 lower = local_midnight(monday);
    if (lower < now - 8 * 86400) lower = now - 8 * 86400;
    sqlite3_int64 upper = local_midnight(monday + 7) - 1;
    if (upper > now + 35 * 86400) upper = now + 35 * 86400;
    if (status == SQLITE_OK) {
        while ((status = sqlite3_step(row)) == SQLITE_ROW) {
            size_t work = find_work(following, sqlite3_column_text16(row, 0));
            if (work == following->work_count) continue;
            sqlite3_int64 begins = sqlite3_column_int64(row, 2), ends = sqlite3_column_int64(row, 4);
            sqlite3_int64 forecast_end = ends < upper ? ends : upper;
            const char *rule = (const char *)sqlite3_column_text(row, 3);
            bool has_forecast = false;
            if (rule && forecast_end >= lower && begins <= forecast_end) {
                sqlite3_int64 instant = begins;
                const bool monthly = strcmp(rule, "P1M") == 0;
                int interval = strcmp(rule, "P7D") == 0 ? 7 * 86400 : strcmp(rule, "P1D") == 0 ? 86400 : 0;
                SYSTEMTIME start = utc_parts(begins);
                int offset = 0;
                if (instant < lower && interval) instant += ((lower - instant + interval - 1) / interval) * interval;
                if (instant < lower && monthly) {
                    SYSTEMTIME first = utc_parts(lower);
                    offset = (first.wYear - start.wYear) * 12 + first.wMonth - start.wMonth;
                    instant = monthly_time(start, offset);
                    if (instant < lower) instant = monthly_time(start, ++offset);
                }
                for (int count = 0; instant >= lower && instant <= forecast_end && count < 9; ++count) {
                    SYSTEMTIME utc = utc_parts(instant), local;
                    if (SystemTimeToTzSpecificLocalTimeEx(NULL, &utc, &local)) {
                        Day day = calendar_day(local);
                        if (day >= monday && day < monday + 7) {
                            has_forecast = true;
                            if (!work_has_airing(following, work, day, day)) {
                                Airing airing = { .work = work, .day = day, .estimated = true, .aired = instant <= now };
                                swprintf(airing.time, ARRAYSIZE(airing.time), L"%02u:%02u", (unsigned)local.wHour, (unsigned)local.wMinute);
                                if (!append_reference(following, &capacity, airing)) { status = SQLITE_NOMEM; break; }
                            }
                        }
                    }
                    if (monthly) instant = monthly_time(start, ++offset);
                    else if (interval) instant += interval;
                    else break;
                }
                if (status == SQLITE_NOMEM) break;
            }
            int weekday = sqlite3_column_int(row, 1);
            if (weekday >= 1 && weekday <= 7) {
                if (following->works[work].weekday < 0) following->works[work].weekday = weekday % 7;
                Day day = monday + weekday - 1;
                sqlite3_int64 marker = local_midnight(day);
                if (!has_forecast && marker + 86400 > lower && marker <= upper &&
                    marker <= sqlite3_column_int64(row, 5) && marker >= sqlite3_column_int64(row, 6) - 86400 &&
                    !work_has_airing(following, work, monday, monday + 6)) {
                    if (!append_reference(following, &capacity, (Airing){.work = work, .day = day, .pending = true})) {
                        status = SQLITE_NOMEM;
                        break;
                    }
                }
            }
        }
    }
    sqlite3_finalize(row);
    if (status == SQLITE_DONE && following->airing_count > 1) {
        qsort(following->airings, following->airing_count, sizeof *following->airings, compare_airings);
    }
    return status;
}

ScheduleStatus load_following(const wchar_t *snapshot, Day monday, Following *following)
{
    *following = (Following){0};
    sqlite3 *database = NULL;
    ScheduleStatus opened = open_snapshot(snapshot, &database);
    if (opened != SCHEDULE_OK) return opened;
    int status = read_works(database, following);
    if (status == SQLITE_DONE) status = read_links(database, following);
    if (status == SQLITE_DONE) status = read_watch_progress(database, following);
    if (status == SQLITE_DONE) status = read_week(database, monday, following);
    if (status == SQLITE_DONE) status = read_references(database, monday, following);
    sqlite3_close(database);
    if (status == SQLITE_DONE) return SCHEDULE_OK;
    free_following(following);
    return SCHEDULE_UNREADABLE;
}

bool sample_following(Day monday, Day current, Following *following)
{
    static const struct {
        const wchar_t *title;
        const wchar_t *summary;
        int weekday;
        int episode;
        const wchar_t *time;
    } stories[] = {
        {L"海风来信", L"夏天的最后一趟慢车驶入海边小站。两位旧友沿着退潮的海岸，寻找一封寄错的信。", 0, 8, L"20:30"},
        {L"银河末班车", L"末班车开走以后，站台上的时刻表亮起了一个从未出现过的目的地。", 2, 5, L"21:30"},
        {L"樱花小径", L"每逢花开，小径尽头的旧书铺就会收到一张从明年寄来的明信片。", 5, 10, L"19:30"}
    };
    *following = (Following){0};
    following->works = calloc(ARRAYSIZE(stories), sizeof *following->works);
    following->airings = calloc(ARRAYSIZE(stories), sizeof *following->airings);
    if (!following->works || !following->airings) {
        free_following(following);
        return false;
    }
    Day sample_week = calendar_monday(current);
    for (size_t index = 0; index < ARRAYSIZE(stories); ++index) {
        FollowedWork *work = &following->works[following->work_count++];
        work->id = _wcsdup(stories[index].title);
        work->title = _wcsdup(stories[index].title);
        work->summary = _wcsdup(stories[index].summary);
        work->art = 110 + (unsigned)index;
        work->weekday = (stories[index].weekday + 1) % 7;
        work->matched = true;
        work->links = calloc(2, sizeof *work->links);
        if (!work->id || !work->title || !work->summary || !work->links) {
            free_following(following);
            return false;
        }
        work->link_count = index == 0 ? 2 : 1;
        work->links[0] = (PlaybackLink){_wcsdup(L"我的播放地址"), _wcsdup(L"https://example.org/watch"), true};
        if (work->link_count == 2) {
            work->links[1] = (PlaybackLink){_wcsdup(L"备用播放地址"), _wcsdup(L"https://example.org/alternate"), false};
        }
        for (size_t link = 0; link < work->link_count; ++link) {
            if (!work->links[link].name || !work->links[link].url) {
                free_following(following);
                return false;
            }
        }
        Day air_day = sample_week + stories[index].weekday;
        SYSTEMTIME date = calendar_parts(air_day);
        swprintf(work->next_time, ARRAYSIZE(work->next_time), L"%02u月%02u日 %ls",
                 (unsigned)date.wMonth, (unsigned)date.wDay, stories[index].time);
        if (monday == sample_week) {
            Airing *airing = &following->airings[following->airing_count++];
            *airing = (Airing){ .work = index, .day = air_day, .episode = stories[index].episode, .aired = air_day < current };
            wcscpy(airing->time, stories[index].time);
        }
    }
    return true;
}

void free_following(Following *following)
{
    for (size_t index = 0; index < following->work_count; ++index) {
        FollowedWork *work = &following->works[index];
        free(work->id);
        free(work->title);
        free(work->summary);
        free(work->resume_url);
        for (size_t link = 0; link < work->link_count; ++link) {
            free(work->links[link].name);
            free(work->links[link].url);
        }
        free(work->links);
    }
    free(following->works);
    free(following->airings);
    *following = (Following){0};
}

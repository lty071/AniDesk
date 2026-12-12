#include "catalog.h"

#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t subjects[] = L"https://api.bgm.tv/v0/subjects";
static const wchar_t search_url[] = L"https://api.bgm.tv/v0/search/subjects?limit=30";

static HttpResponse fetch(void *context, const wchar_t *url, const char *json)
{
    HttpClient *client = context;
    return http_request(client, url, json, 4 * 1024 * 1024);
}

void catalog_open(Catalog *catalog, volatile LONG *cancel)
{
    http_open(&catalog->http, cancel);
    catalog->request = fetch;
    catalog->context = &catalog->http;
}

void catalog_close(Catalog *catalog)
{
    http_close(&catalog->http);
}

static wchar_t *string_column(sqlite3_stmt *row, int column)
{
    const char *text = (const char *)sqlite3_column_text(row, column);
    return storage_wide(text ? text : "");
}

static bool read_entry(sqlite3_stmt *row, int year, Quarter quarter, Day now, LibraryItem *item)
{
    *item = (LibraryItem){.bangumi = sqlite3_column_int64(row, 0), .title = string_column(row, 1),
        .original = string_column(row, 2), .summary = string_column(row, 3), .cover_url = string_column(row, 4),
        .start = string_column(row, 5), .year = year, .quarter = quarter, .weekday = -1, .rating = -1};
    wchar_t id[38];
    swprintf(id, ARRAYSIZE(id), L"bgm:%lld", (long long)item->bangumi);
    item->id = _wcsdup(id);
    const wchar_t *status = L"unknown";
    SYSTEMTIME start;
    if (library_date(item->start, &start) && start.wYear >= 1601) {
        Day age = now - calendar_day(start);
        status = age < 0 ? L"upcoming" : age > 150 ? L"finished" : L"airing";
        if (!year) {
            item->year = start.wYear;
            item->quarter = (Quarter)((start.wMonth - 1) / 3);
        }
    }
    if (!item->year) {
        SYSTEMTIME today = calendar_parts(now);
        item->year = today.wYear;
        item->quarter = (Quarter)((today.wMonth - 1) / 3);
    }
    item->status = _wcsdup(status);
    storage_cover_name((const char *)sqlite3_column_text(row, 4), item->cover_key);
    return item->bangumi > 0 && item->id && item->title && *item->title && item->original &&
           item->summary && item->cover_url && item->start && item->status;
}

static bool add_entry(LibraryItems *items, LibraryItem *entry)
{
    for (size_t i = 0; i < items->count; ++i) {
        if (items->items[i].bangumi != entry->bangumi) continue;
        library_free_item(&items->items[i]);
        items->items[i] = *entry;
        *entry = (LibraryItem){0};
        return true;
    }
    return library_append_item(items, entry);
}

static bool read_page(sqlite3 *db, const char *json, int year, Quarter quarter, LibraryItems *items, int *total, int *found)
{
    sqlite3_stmt *row = NULL;
    const char header[] = "SELECT coalesce(json_extract(?1,'$.total'),0),json_array_length(?1,'$.data')"
        " WHERE json_valid(?1) AND json_type(?1,'$.data')='array'"
        " AND coalesce(json_type(?1,'$.total'),'null') IN ('integer','null')";
    bool ok = json && sqlite3_prepare_v2(db, header, -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text(row, 1, json, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    if (ok) {
        *total = sqlite3_column_int(row, 0);
        *found = sqlite3_column_int(row, 1);
        ok = *total >= 0 && *found >= 0 && *found <= 100;
    }
    sqlite3_finalize(row);
    if (!ok) return false;
    const char sql[] = "SELECT json_extract(value,'$.id'),coalesce(nullif(trim(json_extract(value,'$.name_cn')),''),"
        " json_extract(value,'$.name'),''),json_extract(value,'$.name'),json_extract(value,'$.summary'),"
        " coalesce(nullif(json_extract(value,'$.images.medium'),''),nullif(json_extract(value,'$.images.common'),''),"
        " nullif(json_extract(value,'$.images.large'),''),json_extract(value,'$.images.grid')),json_extract(value,'$.date')"
        " FROM json_each(?1,'$.data') WHERE type='object' AND json_type(value,'$.id')='integer'";
    row = NULL;
    int state = sqlite3_prepare_v2(db, sql, -1, &row, NULL);
    if (state == SQLITE_OK) state = sqlite3_bind_text(row, 1, json, -1, SQLITE_STATIC);
    int read = 0;
    Day today = calendar_today();
    while (state == SQLITE_OK && (state = sqlite3_step(row)) == SQLITE_ROW) {
        LibraryItem entry;
        state = read_entry(row, year, quarter, today, &entry) && add_entry(items, &entry) ? SQLITE_OK : SQLITE_ERROR;
        library_free_item(&entry);
        ++read;
    }
    sqlite3_finalize(row);
    return state == SQLITE_DONE && read == *found;
}

static bool collect_month(Catalog *catalog, sqlite3 *db, int year, Quarter quarter, int month, LibraryItems *items)
{
    int offset = 0, known_total = 0;
    for (int page = 0; page < 30 && !http_cancelled(catalog->http.cancel); ++page) {
        wchar_t url[256];
        swprintf(url, ARRAYSIZE(url), L"%ls?type=2&sort=date&year=%d&month=%d&limit=100&offset=%d",
            subjects, year, month, offset);
        HttpResponse response = catalog->request(catalog->context, url, NULL);
        int total = 0, found = 0;
        bool ok = response.status == 200 && read_page(db, response.body, year, quarter, items, &total, &found);
        free(response.body);
        if (!ok || (!found && offset < total) || (known_total && total != known_total)) return false;
        known_total = total;
        offset += found;
        if ((total && offset >= total) || (!total && found < 100)) return true;
    }
    return false;
}

bool catalog_season(Catalog *catalog, int year, Quarter quarter, LibraryItems *items)
{
    sqlite3 *db = NULL;
    bool success = sqlite3_open(":memory:", &db) == SQLITE_OK;
    int first_month = (int)quarter * 3 + 1;
    for (int month = first_month; success && month < first_month + 3; ++month)
        success = collect_month(catalog, db, year, quarter, month, items);
    sqlite3_close(db);
    if (!success) library_free_items(items);
    return success;
}

bool catalog_search(Catalog *catalog, const wchar_t *query, LibraryItems *items)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *row = NULL;
    char *utf8 = storage_utf8(query);
    bool ok = utf8 && sqlite3_open(":memory:", &db) == SQLITE_OK && sqlite3_prepare_v2(db,
        "SELECT json_object('keyword',?1,'sort','match','filter',json('{\"type\":[2],\"nsfw\":false}'))",
        -1, &row, NULL) == SQLITE_OK && sqlite3_bind_text(row, 1, utf8, -1, SQLITE_STATIC) == SQLITE_OK
        && sqlite3_step(row) == SQLITE_ROW;
    if (ok) {
        HttpResponse response = catalog->request(catalog->context, search_url, (const char *)sqlite3_column_text(row, 0));
        int total, found;
        ok = response.status == 200 && read_page(db, response.body, 0, WINTER, items, &total, &found);
        free(response.body);
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    free(utf8);
    if (!ok) library_free_items(items);
    return ok;
}

bool catalog_saved_covers(const wchar_t *database, unsigned scope, LibraryItems *items)
{
    const char sql[] = "SELECT DISTINCT a.cover_url FROM anime a WHERE a.cover_url<>'' AND coalesce(a.cover_data,'')=''"
        " AND ((?1 AND EXISTS(SELECT 1 FROM follow_records f WHERE f.anime_id=a.id))"
        " OR (?2 AND EXISTS(SELECT 1 FROM backlog_records b WHERE b.anime_id=a.id))"
        " OR (?3 AND EXISTS(SELECT 1 FROM archive_records r WHERE r.anime_id=a.id)))";
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    int state = db ? sqlite3_prepare_v2(db, sql, -1, &row, NULL) : SQLITE_CANTOPEN;
    if (state == SQLITE_OK) state = sqlite3_bind_int(row, 1, (scope & COVERS_FOLLOWING) != 0);
    if (state == SQLITE_OK) state = sqlite3_bind_int(row, 2, (scope & COVERS_BACKLOG) != 0);
    if (state == SQLITE_OK) state = sqlite3_bind_int(row, 3, (scope & COVERS_ARCHIVE) != 0);
    while (state == SQLITE_OK && (state = sqlite3_step(row)) == SQLITE_ROW) {
        const char *url = (const char *)sqlite3_column_text(row, 0);
        LibraryItem item = {.cover_url = url ? storage_wide(url) : NULL};
        storage_cover_name(url, item.cover_key);
        state = item.cover_url && library_append_item(items, &item) ? SQLITE_OK : SQLITE_NOMEM;
        library_free_item(&item);
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    if (state != SQLITE_DONE) library_free_items(items);
    return state == SQLITE_DONE;
}

static bool cache_folder(wchar_t *folder, size_t capacity, const wchar_t *directory)
{
    DWORD attributes = GetFileAttributesW(directory);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    int count = swprintf(folder, capacity, L"%ls\\covers", directory);
    if (count < 0 || (size_t)count >= capacity) return false;
    if (CreateDirectoryW(folder, NULL)) return true;
    attributes = GetFileAttributesW(folder);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool catalog_cover(Catalog *catalog, const wchar_t *directory, const wchar_t *url, const wchar_t *key)
{
    const wchar_t prefix[] = L"https://lain.bgm.tv/";
    if (!url || _wcsnicmp(url, prefix, ARRAYSIZE(prefix) - 1) || !*key || http_cancelled(catalog->http.cancel)) return false;
    wchar_t folder[PORTABLE_PATH_LENGTH], target[PORTABLE_PATH_LENGTH], temporary[PORTABLE_PATH_LENGTH];
    if (!cache_folder(folder, ARRAYSIZE(folder), directory)) return false;
    int count = swprintf(target, ARRAYSIZE(target), L"%ls\\%ls", folder, key);
    if (count < 0 || count >= (int)ARRAYSIZE(target)) return false;
    if (GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES) return false;
    HttpResponse response = catalog->request(catalog->context, url, NULL);
    const char *type = response.status == 200 && response.body ? library_image_type(response.body, response.length) : NULL;
    if (!type) { free(response.body); return false; }

    GUID guid;
    wchar_t name[39];
    HRESULT status = CoCreateGuid(&guid);
    int size = SUCCEEDED(status) && StringFromGUID2(&guid, name, ARRAYSIZE(name)) ?
        swprintf(temporary, ARRAYSIZE(temporary), L"%ls\\%ls.tmp", folder, name) : -1;
    bool ok = size > 0 && size < (int)ARRAYSIZE(temporary);
    if (ok) {
        HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD written = 0;
        ok = file != INVALID_HANDLE_VALUE;
        if (ok) {
            bool saved = WriteFile(file, response.body, (DWORD)response.length, &written, NULL) && written == response.length;
            CloseHandle(file);
            ok = saved && MoveFileExW(temporary, target, MOVEFILE_WRITE_THROUGH);
            if (!ok) DeleteFileW(temporary);
        }
    }
    free(response.body);
    return ok;
}

#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winhttp.h>

#include "browser_bridge.h"
#include "network.h"

#define HOST "127.0.0.1:18744"
#define TOKEN_LENGTH 64
#define HEADER_LIMIT 8192
#define BODY_LIMIT 8192

typedef struct {
    char nonce[TOKEN_LENGTH + 1];
    wchar_t id[201], url[2049];
    ULONGLONG expires;
} Ticket;

struct BrowserBridge {
    SOCKET listener;
    HANDLE thread;
    volatile LONG stop;
    HWND window;
    UINT changed;
    char token[TOKEN_LENGTH + 1];
    wchar_t display_token[TOKEN_LENGTH + 1];
    wchar_t database[PORTABLE_PATH_LENGTH];
    SRWLOCK tickets_lock;
    Ticket tickets[16];
};

typedef struct {
    char raw[HEADER_LIMIT + BODY_LIMIT + 1];
    char *method, *path, *host, *origin, *authorization, *body;
    size_t length;
} Request;

static bool token_path(const wchar_t *directory, wchar_t path[PORTABLE_PATH_LENGTH])
{
    DWORD attrs = GetFileAttributesW(directory);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    int length = swprintf(path, PORTABLE_PATH_LENGTH, L"%ls\\browser-bridge-c.token", directory);
    return length > 0 && length < PORTABLE_PATH_LENGTH;
}

bool browser_configured(const wchar_t *directory)
{
    wchar_t path[PORTABLE_PATH_LENGTH];
    return token_path(directory, path) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static bool secret(char token[TOKEN_LENGTH + 1])
{
    BYTE bytes[TOKEN_LENGTH / 2];
    if (BCryptGenRandom(NULL, bytes, sizeof bytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return false;
    const char alphabet[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof bytes; ++i) {
        token[i * 2] = alphabet[bytes[i] >> 4];
        token[i * 2 + 1] = alphabet[bytes[i] & 15];
    }
    token[TOKEN_LENGTH] = 0;
    return true;
}

static bool read_token(const wchar_t *directory, char token[TOKEN_LENGTH + 1])
{
    wchar_t path[PORTABLE_PATH_LENGTH];
    if (!token_path(directory, path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND || !secret(token)) return false;
        file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_HIDDEN, NULL);
        DWORD size = 0;
        bool saved = file != INVALID_HANDLE_VALUE && WriteFile(file, token, TOKEN_LENGTH, &size, NULL) &&
                     size == TOKEN_LENGTH && FlushFileBuffers(file);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
            if (!saved) DeleteFileW(path);
        }
        return saved;
    }
    BY_HANDLE_FILE_INFORMATION attributes;
    DWORD size = 0;
    bool ok = GetFileInformationByHandle(file, &attributes) && attributes.nNumberOfLinks == 1 &&
        !(attributes.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        attributes.nFileSizeHigh == 0 && attributes.nFileSizeLow == TOKEN_LENGTH &&
        ReadFile(file, token, TOKEN_LENGTH, &size, NULL) && size == TOKEN_LENGTH;
    CloseHandle(file);
    token[TOKEN_LENGTH] = 0;
    return ok && strspn(token, "0123456789abcdef") == TOKEN_LENGTH;
}

bool browser_episode(const wchar_t *url, int *episode, wchar_t canonical[2049])
{
    if (!url || wcslen(url) > 2048 || !http_playback_url(url)) return false;
    URL_COMPONENTSW parts = {.dwStructSize = sizeof parts, .dwHostNameLength = (DWORD)-1,
        .dwUrlPathLength = (DWORD)-1, .dwExtraInfoLength = (DWORD)-1};
    if (!WinHttpCrackUrl(url, 0, 0, &parts) || !parts.lpszHostName || !parts.lpszUrlPath) return false;
    const wchar_t *host = parts.lpszHostName, *path = parts.lpszUrlPath;
    size_t host_len = parts.dwHostNameLength, path_len = parts.dwUrlPathLength;
    if (host + host_len != path ||
        !((host_len == 8 && _wcsnicmp(host, L"agedm.io", 8) == 0) ||
          (host_len > 9 && _wcsnicmp(host + host_len - 9, L".agedm.io", 9) == 0))) return false;
    if (path_len < 11 || wcsncmp(path, L"/play/", 6) != 0) return false;
    const wchar_t *end = path + path_len;
    const wchar_t *value = path + 6;
    for (int i = 0; i < 2; ++i) {
        size_t length = wcsspn(value, L"0123456789");
        if (!length || value + length >= end || value[length] != L'/') return false;
        value += length + 1;
    }
    size_t digits = wcsspn(value, L"0123456789");
    if (!digits || !(value + digits == end || (value + digits + 1 == end && end[-1] == L'/'))) return false;
    unsigned long parsed = wcstoul(value, NULL, 10);
    if (!parsed || parsed > 100000) return false;
    if (episode) *episode = (int)parsed;
    if (canonical) {
        const wchar_t *prefix = parts.nScheme == INTERNET_SCHEME_HTTP ? L"http" : L"https";
        if (end[-1] == L'/') --end;
        int length = swprintf(canonical, 2049, L"%ls://%.*ls%.*ls", prefix, (int)host_len, host, (int)(end - path), path);
        if (length <= 0 || length >= 2049) return false;
        CharLowerBuffW(canonical + wcslen(prefix) + 3, (DWORD)host_len);
    }
    return true;
}

static bool send_bytes(SOCKET client, const char *data, size_t size)
{
    while (size) {
        int sent = send(client, data, size > INT_MAX ? INT_MAX : (int)size, 0);
        if (sent <= 0) return false;
        data += sent;
        size -= (size_t)sent;
    }
    return true;
}

static bool origin_valid(const char *origin)
{
    if (!origin || !*origin) return true;
    static const char scheme[] = "chrome-extension://";
    size_t prefix = sizeof scheme - 1;
    return strlen(origin) == prefix + 32 && strncmp(origin, scheme, prefix) == 0 &&
        strspn(origin + prefix, "abcdefghijklmnop") == 32;
}

static void reply(SOCKET client, int status, const char *origin, const char *body, bool html)
{
    const char *label = status == 200 ? "OK" : status == 204 ? "No Content" : status == 400 ? "Bad Request" :
        status == 401 ? "Unauthorized" : status == 403 ? "Forbidden" : status == 404 ? "Not Found" :
        status == 409 ? "Conflict" : "Service Unavailable";
    const char *cors = origin && *origin && origin_valid(origin) ? origin : NULL;
    char headers[1024], origin_line[104] = "";
    if (cors) snprintf(origin_line, sizeof origin_line, "Access-Control-Allow-Origin: %s\r\nVary: Origin\r\n", cors);
    size_t length = strlen(body);
    int written = snprintf(headers, sizeof headers,
        "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\nContent-Type: %s; charset=utf-8\r\n"
        "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'none'; frame-ancestors 'none'\r\n"
        "%s%s\r\n", status, label, length, html ? "text/html" : "application/json", origin_line,
        status == 204 && cors ? "Access-Control-Allow-Headers: Authorization, Content-Type\r\n"
            "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Private-Network: true\r\n" : "");
    if (written > 0 && (size_t)written < sizeof headers && send_bytes(client, headers, (size_t)written))
        send_bytes(client, body, length);
}

static bool set_header(Request *request, char *name, char *value, bool *content_length)
{
    char **field = NULL;
    if (_stricmp(name, "Host") == 0) field = &request->host;
    else if (_stricmp(name, "Origin") == 0) field = &request->origin;
    else if (_stricmp(name, "Authorization") == 0) field = &request->authorization;
    else if (_stricmp(name, "Transfer-Encoding") == 0) return false;
    else if (_stricmp(name, "Content-Length") == 0) {
        if (*content_length || !*value || strspn(value, "0123456789") != strlen(value)) return false;
        unsigned long size = strtoul(value, NULL, 10);
        if (size > BODY_LIMIT) return false;
        request->length = (size_t)size;
        *content_length = true;
    }
    if (field) {
        if (*field) return false;
        *field = value;
    }
    return true;
}

static bool request_headers(Request *request, char *header_end)
{
    char *line = strstr(request->raw, "\r\n");
    if (!line || line == header_end) return false;
    *line = 0;
    request->method = request->raw;
    request->path = strchr(request->method, ' ');
    if (!request->path) return false;
    *request->path++ = 0;
    char *version = strchr(request->path, ' ');
    if (!version || (strcmp(version, " HTTP/1.1") && strcmp(version, " HTTP/1.0"))) return false;
    *version = 0;
    bool content_length = false;
    for (line += 2; line < header_end;) {
        char *next = strstr(line, "\r\n");
        if (!next || next > header_end) return false;
        *next = 0;
        char *value = strchr(line, ':');
        if (!value || line == value || *line == ' ' || *line == '\t') return false;
        *value++ = 0;
        while (*value == ' ' || *value == '\t') ++value;
        char *end = value + strlen(value);
        while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;
        if (!set_header(request, line, value, &content_length)) return false;
        line = next + 2;
    }
    return true;
}

static bool receive(SOCKET client, Request *request)
{
    DWORD timeout = 1000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof timeout);
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (const char *)&timeout, sizeof timeout);
    ULONGLONG deadline = GetTickCount64() + 2500;
    char *end = NULL;
    size_t used = 0;
    while (!end && used < HEADER_LIMIT && GetTickCount64() < deadline) {
        int bytes = recv(client, request->raw + used, (int)(HEADER_LIMIT - used), 0);
        if (bytes <= 0) return false;
        used += (size_t)bytes;
        request->raw[used] = 0;
        end = strstr(request->raw, "\r\n\r\n");
    }
    if (!end || !request_headers(request, end)) return false;
    request->body = end + 4;
    size_t offset = (size_t)(request->body - request->raw);
    size_t target = offset + request->length;
    if (used > target) return false;
    while (used < target && GetTickCount64() < deadline) {
        int bytes = recv(client, request->raw + used, (int)(target - used), 0);
        if (bytes <= 0) return false;
        used += (size_t)bytes;
    }
    request->raw[used] = 0;
    return used == target && !memchr(request->body, '\0', request->length);
}

static bool authorized(const BrowserBridge *bridge, const char *auth)
{
    if (!auth || strlen(auth) != TOKEN_LENGTH + 7 || memcmp(auth, "Bearer ", 7) != 0) return false;
    unsigned mismatch = 0;
    for (size_t i = 0; i < TOKEN_LENGTH; ++i) mismatch |= (unsigned)(auth[i + 7] ^ bridge->token[i]);
    return mismatch == 0;
}

static bool watchable(sqlite3 *db, const char *id, bool from_player)
{
    sqlite3_stmt *row = NULL;
    const char *sql = from_player ? "SELECT 1 FROM anime WHERE id=?1" :
        "SELECT 1 FROM follow_records WHERE anime_id=?1 UNION ALL SELECT 1 FROM backlog_records WHERE anime_id=?1 LIMIT 1";
    bool ok = db && id && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK
        && sqlite3_bind_text(row, 1, id, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    sqlite3_finalize(row);
    return ok;
}

static bool watchable_wide(const BrowserBridge *bridge, const wchar_t *id)
{
    sqlite3 *db = storage_read(bridge->database);
    char *encoded = storage_utf8(id);
    bool ok = watchable(db, encoded, false);
    free(encoded);
    sqlite3_close(db);
    return ok;
}

static void library_reply(const BrowserBridge *bridge, SOCKET client, const Request *request, bool backlog_only)
{
    sqlite3 *db = storage_read(bridge->database);
    sqlite3_stmt *row = NULL;
    const char sql[] = "SELECT json_object('items',json_group_array(json_object('id',a.id,"
        "'title',coalesce(nullif(a.title_cn,''),a.title_native),'watched_episode',coalesce(b.watched_episode,p.watched_episode,0),"
        "'collection',CASE WHEN b.anime_id IS NOT NULL AND f.anime_id IS NOT NULL AND NOT ?1 THEN '追更 / 补番'"
        " WHEN b.anime_id IS NOT NULL THEN '补番' ELSE '追更' END))) FROM anime a"
        " LEFT JOIN backlog_records b ON b.anime_id=a.id LEFT JOIN follow_records f ON f.anime_id=a.id"
        " LEFT JOIN browser_watch_progress p ON p.anime_id=a.id WHERE b.anime_id IS NOT NULL OR (NOT ?1 AND f.anime_id IS NOT NULL)";
    bool ok = db && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_int(row, 1, backlog_only) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    const char *body = ok ? (const char *)sqlite3_column_text(row, 0) : NULL;
    reply(client, body ? 200 : 503, request->origin, body ? body : "{\"error\":\"本地数据库暂不可用\"}", false);
    sqlite3_finalize(row);
    sqlite3_close(db);
}

static void claim(BrowserBridge *bridge, SOCKET client, const Request *request)
{
    sqlite3 *db = NULL;
    sqlite3_stmt *row = NULL;
    bool ok = request->length > 0 && request->length <= 1024 && sqlite3_open(":memory:", &db) == SQLITE_OK &&
        sqlite3_prepare_v2(db, "SELECT json_extract(?1,'$.ticket') WHERE json_valid(?1) AND json_type(?1,'$.ticket')='text'",
            -1, &row, NULL) == SQLITE_OK && sqlite3_bind_text(row, 1, request->body, -1, SQLITE_STATIC) == SQLITE_OK &&
        sqlite3_step(row) == SQLITE_ROW;
    const char *nonce = ok ? (const char *)sqlite3_column_text(row, 0) : NULL;
    Ticket ticket = {0};
    if (nonce && strlen(nonce) == TOKEN_LENGTH) {
        AcquireSRWLockExclusive(&bridge->tickets_lock);
        ULONGLONG now = GetTickCount64();
        for (size_t i = 0; i < ARRAYSIZE(bridge->tickets); ++i) {
            Ticket *entry = &bridge->tickets[i];
            if (entry->expires <= now || strcmp(entry->nonce, nonce) != 0) continue;
            ticket = *entry;
            entry->expires = 0;
            break;
        }
        ReleaseSRWLockExclusive(&bridge->tickets_lock);
    }
    sqlite3_finalize(row);
    char *id = NULL, *url = NULL;
    const char *body = NULL;
    row = NULL;
    if (ticket.expires && watchable_wide(bridge, ticket.id)) {
        id = storage_utf8(ticket.id);
        url = storage_utf8(ticket.url);
        if (id && url && sqlite3_prepare_v2(db, "SELECT json_object('token',?1,'anime_id',?2,'url',?3)", -1, &row, NULL) == SQLITE_OK &&
            sqlite3_bind_text(row, 1, bridge->token, -1, SQLITE_STATIC) == SQLITE_OK &&
            sqlite3_bind_text(row, 2, id, -1, SQLITE_STATIC) == SQLITE_OK &&
            sqlite3_bind_text(row, 3, url, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW)
            body = (const char *)sqlite3_column_text(row, 0);
    }
    reply(client, body ? 200 : 400, request->origin, body ? body : "{\"error\":\"启动已过期，请从 AniDesk C 版重新打开播放地址\"}", false);
    sqlite3_finalize(row);
    sqlite3_close(db);
    free(id); free(url);
}

static bool update_watch(sqlite3 *db, const char *id, const char *event, const char *at, const char *url,
                         int episode, double seconds, bool complete, bool *changed)
{
    char *insert = sqlite3_mprintf("INSERT OR IGNORE INTO browser_watch_progress(anime_id) VALUES(%Q);"
        " INSERT OR IGNORE INTO shared_browser_watch_events(event_id,anime_id,completed_at) VALUES(%Q,%Q,%Q)",
        id, event, id, at);
    bool ok = insert && storage_exec(db, insert);
    sqlite3_free(insert);
    *changed = ok && sqlite3_changes(db) == 1;
    if (!*changed) return ok;
    char *progress = sqlite3_mprintf(
        "UPDATE browser_watch_progress SET last_watched_url=%Q,last_watched_episode=%d,last_watched_at=%Q,"
        " last_position_seconds=%!.12g,last_watch_completed=(%d OR (last_watch_completed AND last_watched_url=%Q))"
        " WHERE anime_id=%Q AND (last_watched_at='' OR julianday(%Q)>=julianday(last_watched_at))",
        url, episode, at, seconds, complete ? 1 : 0, url, id, at);
    ok = progress && storage_exec(db, progress);
    sqlite3_free(progress);
    if (ok && complete) {
        char *completed = sqlite3_mprintf(
            "UPDATE backlog_records SET watched_episode=max(watched_episode,%d),updated_at=strftime('%%Y-%%m-%%dT%%H:%%M:%%fZ','now')"
            " WHERE anime_id=%Q AND EXISTS(SELECT 1 FROM browser_watch_progress WHERE anime_id=%Q"
            " AND (browser_completed_at='' OR julianday(%Q)>=julianday(browser_completed_at)));"
            " UPDATE browser_watch_progress SET watched_episode=max(watched_episode,%d),browser_completed_at=%Q"
            " WHERE anime_id=%Q AND (browser_completed_at='' OR julianday(%Q)>=julianday(browser_completed_at))",
            episode, id, id, at, episode, at, id, at);
        ok = completed && storage_exec(db, completed);
        sqlite3_free(completed);
    }
    return ok;
}

static int persist_watch(sqlite3 *db, const char *id, const char *event, const char *at, const char *url,
                         int episode, double position, bool complete, bool from_player, bool *changed)
{
    if (!db || !storage_exec(db, "BEGIN IMMEDIATE")) return 503;
    int status = 503;
    if (!watchable(db, id, from_player)) status = 409;
    else if (update_watch(db, id, event, at, url, episode, position, complete, changed) &&
             storage_exec(db, "COMMIT")) status = 200;
    if (status != 200) storage_exec(db, "ROLLBACK");
    return status;
}

bool browser_record_local(const wchar_t *database, const wchar_t *id, const wchar_t *url, double position, bool complete)
{
    wchar_t canonical[2049];
    char event[TOKEN_LENGTH + 1];
    int episode;
    if (!id || !isfinite(position) || position < 0 || position > 86400 ||
        !browser_episode(url, &episode, canonical) || !secret(event)) return false;
    SYSTEMTIME now;
    GetSystemTime(&now);
    char at[48];
    snprintf(at, sizeof at, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", (unsigned)now.wYear, (unsigned)now.wMonth,
        (unsigned)now.wDay, (unsigned)now.wHour, (unsigned)now.wMinute, (unsigned)now.wSecond, (unsigned)now.wMilliseconds);
    char *owner = storage_utf8(id), *address = storage_utf8(canonical);
    sqlite3 *db = owner && address ? storage_open(database) : NULL;
    bool changed = false;
    bool ok = persist_watch(db, owner, event, at, address, episode, position, complete, true, &changed) == 200 && changed;
    sqlite3_close(db);
    free(owner);
    free(address);
    return ok;
}

double browser_resume_position(const wchar_t *database, const wchar_t *id, const wchar_t *url)
{
    sqlite3 *db = storage_read(database);
    sqlite3_stmt *row = NULL;
    double result = 0;
    if (db && sqlite3_prepare_v2(db, "SELECT last_watched_url,last_position_seconds FROM browser_watch_progress"
        " WHERE anime_id=?1 AND NOT last_watch_completed", -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text16(row, 1, id, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW) {
        const wchar_t *last = sqlite3_column_text16(row, 0);
        wchar_t canonical[2049];
        double position = sqlite3_column_double(row, 1);
        if (last && browser_episode(last, NULL, canonical) && wcscmp(canonical, url) == 0 &&
            isfinite(position) && position > 0 && position <= 86400) result = position;
    }
    sqlite3_finalize(row);
    sqlite3_close(db);
    return result;
}

static int record_watch(sqlite3 *db, const Request *request, bool complete, bool *changed)
{
    const char sql[] = "SELECT json_extract(?1,'$.anime_id'),json_extract(?1,'$.event_id'),json_extract(?1,'$.url'),"
        " json_extract(?1,'$.episode'),coalesce(json_extract(?1,'$.position_seconds'),0),"
        " strftime('%Y-%m-%dT%H:%M:%fZ',json_extract(?1,'$.completed_at')) WHERE json_valid(?1)"
        " AND json_type(?1,'$.anime_id')='text' AND length(json_extract(?1,'$.anime_id')) BETWEEN 1 AND 200"
        " AND json_type(?1,'$.event_id')='text' AND json_type(?1,'$.url')='text'"
        " AND json_type(?1,'$.episode')='integer' AND json_extract(?1,'$.episode') BETWEEN 1 AND 100000"
        " AND coalesce(json_type(?1,'$.position_seconds'),'integer') IN ('integer','real')"
        " AND coalesce(json_extract(?1,'$.position_seconds'),0) BETWEEN 0 AND 86400"
        " AND json_type(?1,'$.completed_at')='text' AND (substr(json_extract(?1,'$.completed_at'),-1)='Z'"
        " OR substr(json_extract(?1,'$.completed_at'),-6) GLOB '[+-][0-9][0-9]:[0-9][0-9]')"
        " AND unixepoch(json_extract(?1,'$.completed_at')) <= unixepoch('now','+5 minutes')";
    sqlite3_stmt *row = NULL;
    int result = 400;
    bool valid = request->length && sqlite3_prepare_v2(db, sql, -1, &row, NULL) == SQLITE_OK &&
        sqlite3_bind_text(row, 1, request->body, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    if (valid) {
        const char *id = (const char *)sqlite3_column_text(row, 0), *event = (const char *)sqlite3_column_text(row, 1);
        const char *source_url = (const char *)sqlite3_column_text(row, 2);
        int episode = sqlite3_column_int(row, 3), route = 0;
        double position = sqlite3_column_double(row, 4);
        const char *at = (const char *)sqlite3_column_text(row, 5);
        wchar_t path[2049], *url = source_url ? storage_wide(source_url) : NULL;
        size_t size = event ? strlen(event) : 0;
        valid = id && event && at && isfinite(position) && size >= 16 && size <= 100 &&
            !event[strspn(event, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")] &&
            (int)strlen(id) == sqlite3_column_bytes(row, 0) && (int)size == sqlite3_column_bytes(row, 1) &&
            url && (int)strlen(source_url) == sqlite3_column_bytes(row, 2) && browser_episode(url, &route, path) && episode == route;
        if (valid) {
            char *canonical = storage_utf8(path);
            result = canonical ? persist_watch(db, id, event, at, canonical, episode, position, complete, false, changed) : 503;
            free(canonical);
        }
        free(url);
    }
    sqlite3_finalize(row);
    return result;
}

static void handle(BrowserBridge *bridge, SOCKET client)
{
    Request request = {0};
    if (!receive(client, &request)) { reply(client, 400, NULL, "{\"error\":\"请求无效\"}", false); return; }
    if (!request.host || strcmp(request.host, HOST) || !origin_valid(request.origin)) {
        reply(client, 403, NULL, "{\"error\":\"不允许此来源\"}", false);
        return;
    }
    if (strcmp(request.method, "OPTIONS") == 0) { reply(client, 204, request.origin, "", false); return; }
    bool get = strcmp(request.method, "GET") == 0, post = strcmp(request.method, "POST") == 0;
    if (get && strcmp(request.path, "/launch") == 0) {
        reply(client, 200, NULL, "<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\"><title>AniDesk C 版</title>"
            "<h2>AniDesk C 版正在连接浏览器</h2><p id=\"status\">连接成功后进入播放页。</p>"
            "<p>请先在当前浏览器加载 C 版浏览器扩展，再从软件打开地址。</p></html>", true);
        return;
    }
    if (post && strcmp(request.path, "/v1/claim") == 0) { claim(bridge, client, &request); return; }
    if (!authorized(bridge, request.authorization)) {
        reply(client, 401, request.origin, "{\"error\":\"C 版连接码无效，请重新连接\"}", false);
        return;
    }
    if (get && strcmp(request.path, "/v1/ping") == 0)
        reply(client, 200, request.origin, "{\"ok\":true,\"protocol\":2}", false);
    else if (get && (strcmp(request.path, "/v1/library") == 0 || strcmp(request.path, "/v1/backlog") == 0))
        library_reply(bridge, client, &request, strcmp(request.path, "/v1/backlog") == 0);
    else if (post && (strcmp(request.path, "/v1/complete") == 0 || strcmp(request.path, "/v1/progress") == 0)) {
        sqlite3 *db = storage_open(bridge->database);
        bool changed = false;
        int status = db ? record_watch(db, &request, strcmp(request.path, "/v1/complete") == 0, &changed) : 503;
        sqlite3_close(db);
        const char *body = status == 400 ? "{\"error\":\"观看记录无效，请检查集数、地址和时间\"}" :
                           status == 409 ? "{\"error\":\"作品已不在追更或补番列表，请重新绑定\"}" :
                           status == 503 ? "{\"error\":\"写入失败，记录将等待重试\"}" :
                           changed ? "{\"ok\":true,\"changed\":true}" : "{\"ok\":true,\"changed\":false}";
        reply(client, status, request.origin, body, false);
        if (status == 200 && changed && bridge->window) PostMessageW(bridge->window, bridge->changed, 0, 0);
    } else reply(client, 404, request.origin, "{\"error\":\"接口不存在\"}", false);
}

static DWORD WINAPI listen_bridge(void *argument)
{
    BrowserBridge *bridge = argument;
    while (!http_cancelled(&bridge->stop)) {
        fd_set sockets;
        FD_ZERO(&sockets);
        FD_SET(bridge->listener, &sockets);
        struct timeval timeout = {0, 200000};
        int ready = select(0, &sockets, NULL, NULL, &timeout);
        if (ready == SOCKET_ERROR) break;
        if (!ready) continue;
        SOCKET client = accept(bridge->listener, NULL, NULL);
        if (client != INVALID_SOCKET) {
            handle(bridge, client);
            closesocket(client);
        }
    }
    return 0;
}

BrowserBridge *browser_start(const wchar_t *database, const wchar_t *directory, HWND window, UINT changed)
{
    sqlite3 *db = storage_open(database);
    if (!db) return NULL;
    sqlite3_close(db);
    BrowserBridge *bridge = calloc(1, sizeof *bridge);
    if (!bridge) return NULL;
    WSADATA winsock;
    if (WSAStartup(MAKEWORD(2, 2), &winsock) != 0) { free(bridge); return NULL; }
    bridge->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    bridge->window = window;
    bridge->changed = changed;
    wcscpy(bridge->database, database);
    InitializeSRWLock(&bridge->tickets_lock);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(C_BROWSER_PORT),
                                  .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)}};
    BOOL exclusive = TRUE;
    if (bridge->listener != INVALID_SOCKET &&
        setsockopt(bridge->listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&exclusive, sizeof exclusive) == 0 &&
        bind(bridge->listener, (const struct sockaddr *)&address, sizeof address) == 0 &&
        listen(bridge->listener, SOMAXCONN) == 0 && read_token(directory, bridge->token)) {
        for (size_t i = 0; i <= TOKEN_LENGTH; ++i) bridge->display_token[i] = (wchar_t)bridge->token[i];
        bridge->thread = CreateThread(NULL, 0, listen_bridge, bridge, 0, NULL);
        if (bridge->thread) return bridge;
    }
    browser_close(bridge);
    return NULL;
}

void browser_close(BrowserBridge *bridge)
{
    if (!bridge) return;
    InterlockedExchange(&bridge->stop, 1);
    if (bridge->thread) {
        WaitForSingleObject(bridge->thread, INFINITE);
        CloseHandle(bridge->thread);
    }
    if (bridge->listener != INVALID_SOCKET) closesocket(bridge->listener);
    WSACleanup();
    SecureZeroMemory(bridge, sizeof *bridge);
    free(bridge);
}

const wchar_t *browser_token(const BrowserBridge *bridge) { return bridge->display_token; }

bool browser_launch(BrowserBridge *bridge, const wchar_t *id, const wchar_t *url, wchar_t address[128])
{
    Ticket ticket = {0};
    if (!bridge || !id || wcslen(id) > 200 || !browser_episode(url, NULL, ticket.url) ||
        !watchable_wide(bridge, id) || !secret(ticket.nonce)) return false;
    wcscpy(ticket.id, id);
    ticket.expires = GetTickCount64() + 120000;
    AcquireSRWLockExclusive(&bridge->tickets_lock);
    size_t oldest = 0;
    for (size_t i = 1; i < ARRAYSIZE(bridge->tickets); ++i)
        if (bridge->tickets[i].expires < bridge->tickets[oldest].expires) oldest = i;
    bridge->tickets[oldest] = ticket;
    ReleaseSRWLockExclusive(&bridge->tickets_lock);
    wchar_t nonce[TOKEN_LENGTH + 1];
    for (size_t i = 0; i <= TOKEN_LENGTH; ++i) nonce[i] = (wchar_t)ticket.nonce[i];
    return swprintf(address, 128, L"http://127.0.0.1:%d/launch#%ls", C_BROWSER_PORT, nonce) > 0;
}

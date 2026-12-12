#include "storage.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <bcrypt.h>

char *storage_utf8(const wchar_t *text)
{
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, NULL, 0, NULL, NULL);
    if (!count) return NULL;
    char *result = malloc((size_t)count);
    if (result && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, -1, result, count, NULL, NULL)) {
        free(result);
        result = NULL;
    }
    return result;
}

wchar_t *storage_wide(const char *text)
{
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (!count) return NULL;
    wchar_t *result = malloc((size_t)count * sizeof *result);
    if (result && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, result, count)) {
        free(result);
        result = NULL;
    }
    return result;
}

bool storage_sha256(const void *data, size_t length, char digest[65])
{
    if (length > ULONG_MAX) return false;
    BCRYPT_ALG_HANDLE algorithm = NULL;
    BYTE bytes[32];
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0) return false;
    bool success = BCryptHash(algorithm, NULL, 0, (BYTE *)data, (ULONG)length, bytes, sizeof bytes) >= 0;
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!success) return false;
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof bytes; ++i) {
        digest[2 * i] = hex[bytes[i] >> 4];
        digest[2 * i + 1] = hex[bytes[i] & 15];
    }
    digest[64] = '\0';
    return true;
}

void storage_cover_name(const char *url, wchar_t name[72])
{
    char digest[65];
    name[0] = 0;
    if (!url || !*url || !storage_sha256(url, strlen(url), digest)) return;
    for (size_t i = 0; i < sizeof digest; ++i) name[i] = (wchar_t)digest[i];
    const char *end = url + strcspn(url, "?#");
    const wchar_t *extension = L".jpg";
    if (end - url >= 4 && _strnicmp(end - 4, ".png", 4) == 0) extension = L".png";
    if (end - url >= 5 && _strnicmp(end - 5, ".jpeg", 5) == 0) extension = L".jpeg";
    if (end - url >= 5 && _strnicmp(end - 5, ".webp", 5) == 0) extension = L".webp";
    wcscpy(name + 64, extension);
}

bool storage_exec(sqlite3 *db, const char *sql)
{
    return sqlite3_exec(db, sql, NULL, NULL, NULL) == SQLITE_OK;
}

bool storage_has_table(sqlite3 *db, const char *name)
{
    sqlite3_stmt *statement = NULL;
    bool exists = sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_schema WHERE name=?1 AND type='table'", -1, &statement, NULL) == SQLITE_OK &&
                  sqlite3_bind_text(statement, 1, name, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW;
    sqlite3_finalize(statement);
    return exists;
}

static sqlite3 *open_path(const wchar_t *filename, int flags)
{
    sqlite3 *db = NULL;
    char *path = storage_utf8(filename);
    if (!path) return NULL;
    int result = sqlite3_open_v2(path, &db, flags, NULL);
    free(path);
    if (result != SQLITE_OK) {
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 3000);
    sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
    return db;
}

sqlite3 *storage_read(const wchar_t *database)
{
    return open_path(database, SQLITE_OPEN_READONLY);
}

static bool execute_migration(sqlite3 *db, int version)
{
    HMODULE module = GetModuleHandleW(NULL);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(200 + version), RT_RCDATA);
    HGLOBAL loaded = resource ? LoadResource(module, resource) : NULL;
    const char *data = loaded ? LockResource(loaded) : NULL;
    size_t length = data ? SizeofResource(module, resource) : 0;
    if (!length) return false;
    char *sql = malloc(length + 1);
    if (!sql) return false;
    memcpy(sql, data, length);
    sql[length] = '\0';
    bool success = storage_exec(db, sql);
    free(sql);
    if (!success) return false;
    static const char *descriptions[] = {"initial", "backlog_rating_airing", "browser_progress", "browser_resume", "follow_browser_watch"};
    sql = sqlite3_mprintf("INSERT INTO schema_migrations VALUES(%d,%Q,CURRENT_TIMESTAMP)", version, descriptions[version - 1]);
    success = sql && storage_exec(db, sql);
    sqlite3_free(sql);
    return success;
}

static int migration_version(sqlite3 *db)
{
    if (!storage_has_table(db, "schema_migrations")) return 0;
    sqlite3_stmt *row = NULL;
    int version = -1;
    if (sqlite3_prepare_v2(db, "SELECT COALESCE(MAX(version),0), COUNT(*) FROM schema_migrations", -1, &row, NULL) == SQLITE_OK &&
        sqlite3_step(row) == SQLITE_ROW && sqlite3_column_int(row, 0) == sqlite3_column_int(row, 1)) {
        version = sqlite3_column_int(row, 0);
    }
    sqlite3_finalize(row);
    return version;
}

bool storage_copy_database(const wchar_t *database, const wchar_t *destination)
{
    HANDLE reserved = CreateFileW(destination, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (reserved == INVALID_HANDLE_VALUE) return false;
    CloseHandle(reserved);
    sqlite3 *src = storage_read(database);
    sqlite3 *dst = open_path(destination, SQLITE_OPEN_READWRITE);
    sqlite3_backup *backup = src && dst ? sqlite3_backup_init(dst, "main", src, "main") : NULL;
    bool success = false;
    if (backup) {
        int copied = sqlite3_backup_step(backup, -1);
        success = sqlite3_backup_finish(backup) == SQLITE_OK && copied == SQLITE_DONE;
        if (success) success = storage_exec(dst, "PRAGMA journal_mode=DELETE");
    }
    sqlite3_close(dst);
    sqlite3_close(src);
    if (!success) DeleteFileW(destination);
    return success;
}

bool storage_valid_copy(const wchar_t *path)
{
    sqlite3 *copy = storage_read(path);
    sqlite3_stmt *check = NULL;
    bool valid = copy && storage_has_table(copy, "c_schedule_cache") && storage_has_table(copy, "anime") &&
        migration_version(copy) == 5 && sqlite3_prepare_v2(copy, "PRAGMA quick_check", -1, &check, NULL) == SQLITE_OK &&
        sqlite3_step(check) == SQLITE_ROW && sqlite3_column_text(check, 0) &&
        strcmp((const char *)sqlite3_column_text(check, 0), "ok") == 0;
    sqlite3_finalize(check);
    sqlite3_close(copy);
    return valid;
}

// Use a SQLite snapshot so committed WAL pages are included. Publish only a
// validated, standalone database and never replace an existing installation.
bool storage_import_portable(const wchar_t *source, const wchar_t *database, const wchar_t *preferences)
{
    const wchar_t *leaf = wcsrchr(source, L'\\');
    if (!leaf || _wcsicmp(leaf + 1, L"data-c") || wcslen(source) + 20 >= PORTABLE_PATH_LENGTH ||
        wcslen(database) + 32 >= PORTABLE_PATH_LENGTH) return false;
    wchar_t path[PORTABLE_PATH_LENGTH], temp[PORTABLE_PATH_LENGTH];
    const wchar_t *suffixes[] = {L"", L"-wal", L"-shm", L"-journal"};
    for (size_t i = 0; i < ARRAYSIZE(suffixes); ++i) {
        swprintf(path, ARRAYSIZE(path), L"%ls%ls", database, suffixes[i]);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    }
    swprintf(path, ARRAYSIZE(path), L"%ls\\anidesk.db", source);
    swprintf(temp, ARRAYSIZE(temp), L"%ls.%lu.tmp", database, GetCurrentProcessId());
    if (!storage_copy_database(path, temp)) return false;
    if (!storage_valid_copy(temp) || !MoveFileW(temp, database)) {
        DeleteFileW(temp);
        return false;
    }
    swprintf(path, ARRAYSIZE(path), L"%ls\\settings.ini", source);
    CopyFileW(path, preferences, TRUE);
    return true;
}

bool storage_snapshot(const wchar_t *database, const wchar_t *directory, const wchar_t *reason)
{
    wchar_t folder[PORTABLE_PATH_LENGTH];
    int size = swprintf(folder, ARRAYSIZE(folder), L"%ls\\backups", directory);
    if (size < 0 || size >= (int)ARRAYSIZE(folder)) return false;
    if (!CreateDirectoryW(folder, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    DWORD attributes = GetFileAttributesW(folder);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    SYSTEMTIME current;
    GetSystemTime(&current);
    static volatile LONG sequence;
    LONG number = InterlockedIncrement(&sequence);
    wchar_t destination[PORTABLE_PATH_LENGTH];
    size = swprintf(destination, ARRAYSIZE(destination),
        L"%ls\\before-%ls-%04u%02u%02u-%02u%02u%02u-%03u-%lu-%ld.db", folder, reason,
        (unsigned)current.wYear, (unsigned)current.wMonth, (unsigned)current.wDay,
        (unsigned)current.wHour, (unsigned)current.wMinute, (unsigned)current.wSecond,
        (unsigned)current.wMilliseconds, GetCurrentProcessId(), number);
    return size > 0 && size < (int)ARRAYSIZE(destination) && storage_copy_database(database, destination);
}

static bool prepare_directory(const wchar_t *database, wchar_t *directory, size_t capacity)
{
    const wchar_t *leaf = wcsrchr(database, L'\\');
    if (!leaf || (size_t)(leaf - database) >= capacity) return false;
    size_t length = (size_t)(leaf - database);
    wmemcpy(directory, database, length);
    directory[length] = L'\0';
    if (!CreateDirectoryW(directory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    DWORD attributes = GetFileAttributesW(directory);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    attributes = GetFileAttributesW(database);
    if (attributes == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
    if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    HANDLE file = CreateFileW(database, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION details;
    bool ordinary = GetFileInformationByHandle(file, &details) && details.nNumberOfLinks == 1;
    CloseHandle(file);
    return ordinary;
}

sqlite3 *storage_open(const wchar_t *database)
{
    wchar_t directory[PORTABLE_PATH_LENGTH];
    if (!prepare_directory(database, directory, ARRAYSIZE(directory))) return NULL;
    sqlite3 *db = open_path(database, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
    if (!db) return NULL;
    bool success = storage_exec(db, "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; BEGIN IMMEDIATE");
    if (success) {
        int old = migration_version(db);
        success = old >= 0 && old <= 5;
        if (success && old < 5 && storage_has_table(db, "anime")) {
            success = storage_snapshot(database, directory, L"migration");
        }
        for (int version = old + 1; success && version <= 5; ++version) success = execute_migration(db, version);
        if (success) success = storage_exec(db,
            "CREATE TABLE IF NOT EXISTS c_schedule_cache("
            " source TEXT PRIMARY KEY, updated_at TEXT NOT NULL, payload TEXT NOT NULL);"
            "CREATE TABLE IF NOT EXISTS c_bangumi_days(bgm_id INTEGER PRIMARY KEY,weekday INTEGER NOT NULL);"
            "CREATE TABLE IF NOT EXISTS c_broadcast_rules(bgm_id INTEGER PRIMARY KEY,starts INTEGER NOT NULL,"
            " recurrence TEXT NOT NULL,ends INTEGER);"
            "CREATE TABLE IF NOT EXISTS c_sync_state(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
            "COMMIT");
    }
    if (success) return db;
    storage_exec(db, "ROLLBACK");
    sqlite3_close(db);
    return NULL;
}

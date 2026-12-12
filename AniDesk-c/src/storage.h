#ifndef ANIDESK_C_STORAGE_H
#define ANIDESK_C_STORAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>
#include <sqlite3.h>

#define PORTABLE_PATH_LENGTH 32768

char *storage_utf8(const wchar_t *text);
wchar_t *storage_wide(const char *text);
bool storage_sha256(const void *data, size_t length, char digest[65]);
void storage_cover_name(const char *url, wchar_t name[72]);
bool storage_exec(sqlite3 *db, const char *sql);
bool storage_has_table(sqlite3 *db, const char *name);
sqlite3 *storage_read(const wchar_t *database);
sqlite3 *storage_open(const wchar_t *database);
bool storage_import_portable(const wchar_t *source, const wchar_t *database, const wchar_t *preferences);
bool storage_valid_copy(const wchar_t *path);
bool storage_copy_database(const wchar_t *database, const wchar_t *destination);
bool storage_snapshot(const wchar_t *database, const wchar_t *directory, const wchar_t *reason);

#endif

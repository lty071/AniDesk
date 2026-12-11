#ifndef ANIDESK_C_BACKUP_H
#define ANIDESK_C_BACKUP_H

#include <stdbool.h>
#include <stddef.h>
#include <wchar.h>

typedef enum { BACKUP_FOLLOWING, BACKUP_BACKLOG, BACKUP_ARCHIVE } BackupKind;

typedef struct {
    BackupKind kind;
    unsigned restored;
    wchar_t message[160];
} BackupResult;

bool backup_kind(const wchar_t *name, BackupKind *kind);
bool backup_import(const wchar_t *database, const wchar_t *directory, const wchar_t *file, BackupResult *result);
bool backup_export(const wchar_t *database, const wchar_t *file, BackupKind kind, BackupResult *result);

#endif

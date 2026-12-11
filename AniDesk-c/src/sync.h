#ifndef ANIDESK_C_SYNC_H
#define ANIDESK_C_SYNC_H

#include <stdbool.h>
#include <windows.h>
#include <sqlite3.h>

typedef struct {
    int status;
    unsigned retry_after;
    char *body;
} SyncResponse;

/* A successful transport returns its response body with malloc ownership. */
typedef SyncResponse (*SyncRequest)(void *context, const wchar_t *url, const char *json);

typedef struct {
    unsigned updated;
    unsigned unmatched;
    unsigned failed;
    unsigned cached_sources;
    unsigned refreshed_sources;
    int anilist_status;
    int bangumi_status;
    int broadcasts_status;
    bool limited;
    bool storage_error;
    bool cancelled;
} SyncReport;

SyncReport sync_schedule(const wchar_t *database, SyncRequest request, void *context, volatile LONG *cancel);
SyncReport sync_schedule_for(const wchar_t *database, const wchar_t *only, SyncRequest request, void *context, volatile LONG *cancel);
bool sync_cache_feed(sqlite3 *db, const char *source, const char *body, const char *updated_at);
void sync_restore_cache_files(const wchar_t *database, const wchar_t *directory);

#endif

#ifndef ANIDESK_C_LIBRARY_H
#define ANIDESK_C_LIBRARY_H

#include "schedule.h"
#include "storage.h"

typedef enum { LIBRARY_SEASON, LIBRARY_BACKLOG, LIBRARY_ARCHIVE, LIBRARY_COUNT } LibraryKind;
typedef enum { WINTER, SPRING, SUMMER, FALL } Quarter;

typedef struct {
    wchar_t *id, *title, *original, *summary, *cover_url, *start, *status, *note, *finished, *resume;
    wchar_t cover_key[72];
    sqlite3_int64 bangumi;
    int year;
    Quarter quarter;
    unsigned art;
    bool embedded, followed, archived;
    int episode, resume_episode, seconds, weekday;
    bool complete, weekday_estimated;
    double rating; /* Negative means unrated. */
} LibraryItem;

typedef struct {
    LibraryItem *items;
    size_t count, capacity;
} LibraryItems;

typedef struct {
    wchar_t *id, *name, *url;
    bool preferred;
} LibraryLink;

typedef struct {
    LibraryLink *items;
    size_t count;
} LibraryLinks;

typedef enum {
    LIBRARY_OK, LIBRARY_DATABASE_ERROR, LIBRARY_NOT_FOUND, LIBRARY_ALREADY_ARCHIVED,
    LIBRARY_INVALID_DATE, LIBRARY_INVALID_PROGRESS, LIBRARY_INVALID_RATING, LIBRARY_INVALID_TITLE,
    LIBRARY_INVALID_URL, LIBRARY_INVALID_COVER
} LibraryResult;

typedef enum {
    WORK_FOLLOW, WORK_UNFOLLOW, WORK_ADD_BACKLOG, WORK_ADD_ARCHIVE, WORK_PROGRESS, WORK_FINISH_BACKLOG, WORK_FINISH_FOLLOWING,
    WORK_DELETE_BACKLOG, WORK_SAVE_DATE, WORK_SAVE_NOTE, WORK_SAVE_RATING,
    WORK_RESTORE, WORK_DELETE_ARCHIVE, LINK_ADD, LINK_PREFER, LINK_MOVE, LINK_DELETE
} LibraryAction;

typedef struct {
    const wchar_t *id, *title, *original, *cover_file, *date, *note;
    const wchar_t *link, *name, *url;
    const LibraryItem *remote;
    int episode;
    double rating;
} LibraryEdit;

const char *quarter_name(Quarter quarter);
const wchar_t *quarter_label(Quarter quarter);
bool library_date(const wchar_t *text, SYSTEMTIME *date);
bool library_contains(const wchar_t *text, const wchar_t *query);
const char *library_image_type(const void *data, size_t length);
const wchar_t *library_result_text(LibraryResult result);
bool library_read(const wchar_t *database, LibraryKind kind, int year, Quarter quarter, LibraryItems *result);
bool library_search_local(const wchar_t *database, const wchar_t *query, LibraryItems *result);
bool library_read_links(const wchar_t *database, const wchar_t *id, LibraryLinks *links);
void library_free_links(LibraryLinks *links);
void library_free_items(LibraryItems *items);
LibraryResult library_write(const wchar_t *database, LibraryAction action, const LibraryEdit *edit);

/* Catalog ingestion shares the same identity rules as individual search results. */
bool library_append_item(LibraryItems *items, LibraryItem *entry);
void library_free_item(LibraryItem *entry);
bool library_cache_subjects(const wchar_t *database, const LibraryItems *items);

#endif

#ifndef ANIDESK_C_LIBRARY_VIEW_H
#define ANIDESK_C_LIBRARY_VIEW_H

#include "graphics.h"
#include "library.h"

typedef enum { FIELD_QUERY, FIELD_YEAR, FIELD_PROGRESS, FIELD_DATE, FIELD_RATING, FIELD_COUNT } LibraryField;

typedef struct {
    LibraryItems data;
    size_t selected;
    float scroll, detail_scroll;
    bool loaded;
} LibraryPane;

typedef struct {
    LibraryPane panes[LIBRARY_COUNT];
    LibraryLinks links;
    int year;
    Quarter quarter;
    bool list;
    wchar_t query[160], year_text[5], progress[8], date[16], rating[8];
    Rect fields[FIELD_COUNT];
} LibraryView;

void library_view_init(LibraryView *view, Day today);
void library_view_free(LibraryView *view);
bool library_view_load(LibraryView *view, const wchar_t *database, LibraryKind kind, bool sample, bool keep_inputs);
void library_view_empty_season(LibraryView *view);
void library_view_select(LibraryView *view, LibraryKind kind, size_t index);
const LibraryItem *library_view_item(const LibraryView *view, LibraryKind kind);
bool library_rating_dirty(const LibraryView *view, const LibraryItem *item);
void library_view_filter(LibraryView *view);
void library_view_today(wchar_t date[16]);
wchar_t *library_view_field(LibraryView *view, LibraryField field, unsigned *capacity);

#endif

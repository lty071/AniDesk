#ifndef ANIDESK_C_LIBRARY_DIALOGS_H
#define ANIDESK_C_LIBRARY_DIALOGS_H

#include "page_ui.h"

typedef struct {
    Theme theme;
    HBRUSH surface;
} DialogColors;

COLORREF dialog_rgb(unsigned color);
void dialog_colors_open(DialogColors *colors, Theme theme);
void dialog_colors_close(DialogColors *colors);
INT_PTR dialog_color(DialogColors *colors, UINT message, WPARAM wparam);
bool dialog_file(HWND window, bool save, const wchar_t *filter, const wchar_t *extension,
                 wchar_t *path, DWORD capacity);
void dialog_trim(wchar_t *text);
bool dialog_manual_work(HWND parent, Theme theme, LibraryKind kind, const wchar_t *database);
bool dialog_search_work(HWND parent, Theme theme, LibraryKind kind, const wchar_t *database, LibraryItem *added);
bool dialog_link_form(HWND parent, Theme theme, const wchar_t *database, const wchar_t *id, bool first);
bool dialog_select_link(HWND parent, Theme theme, const wchar_t *title, const LibraryLinks *links, size_t *selected);
bool dialog_choose_date(HWND parent, Theme theme, const wchar_t *current, wchar_t date[16]);
void dialog_browser(HWND parent, Theme theme, const wchar_t *token, const wchar_t *extension);
bool dialog_read_note(HWND parent, Theme theme, const wchar_t *database, const wchar_t *preferences,
                      const LibraryItem *item, const wchar_t *date);

#endif

#ifndef ANIDESK_C_PLAYER_H
#define ANIDESK_C_PLAYER_H

#include "following_page.h"

HWND player_open(HWND existing, HWND owner, UINT changed, Theme theme, const wchar_t *database,
                 const wchar_t *directory, const wchar_t *id, const wchar_t *title, const wchar_t *url, bool resume, int episode);
void player_close(HWND window);

#endif

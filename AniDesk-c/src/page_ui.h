#ifndef ANIDESK_C_PAGE_UI_H
#define ANIDESK_C_PAGE_UI_H

#include "following_page.h"

typedef struct {
    const wchar_t *key;
    const wchar_t *name;
    const wchar_t *description;
    unsigned base, surface, text, muted, primary, secondary, soft, border, sidebar, alternate;
    unsigned primary_text, gradient_end;
} Palette;

const Palette *page_palette(Theme theme);
float width_of(Rect rect);
float height_of(Rect rect);
float clamp_offset(float value, float limit);
bool contains(Rect rect, float x, float y);
Rect intersection(Rect first, Rect second);
int add_hit(FollowingPage *page, Rect rect, PageAction action, size_t index);
void button(FollowingPage *page, Graphics *graphics, Rect rect, Rect clip, const wchar_t *label,
            PageAction action, size_t index, bool primary, bool selected);
void page_header(Graphics *graphics, const Palette *palette, float x, const wchar_t *title, const wchar_t *description);
void scroll_bar(FollowingPage *page, Graphics *graphics, Rect track, PageAction action, float value, float maximum);
void library_view_render(FollowingPage *page, Graphics *graphics, Rect view, LibraryKind kind);

#endif

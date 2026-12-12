#include <assert.h>
#include <stdio.h>

#include "page_ui.h"

static PageHit control(const FollowingPage *page, PageAction action, size_t value)
{
    for (size_t index = 0; index < page->hit_count; ++index) {
        PageHit hit = page->hits[index];
        if (hit.action == action && hit.index == value) return hit;
    }
    return (PageHit){0};
}

static PageHit center_hit(const FollowingPage *page, PageAction action, size_t value)
{
    PageHit region = control(page, action, value);
    assert(region.action == action);
    return page_hit_at(page, (region.area.left + region.area.right) / 2, (region.area.top + region.area.bottom) / 2);
}

static void render(FollowingPage *page, float width, float height)
{
    Graphics graphics;
    IWICBitmap *bitmap = NULL;
    assert(graphics_init(&graphics, NULL));
    assert(graphics_bitmap(&graphics, (unsigned)width, (unsigned)height, &bitmap));
    graphics_begin(&graphics);
    page_render(page, &graphics, width, height);
    assert(graphics_end(&graphics));
    graphics_release(&graphics);
    IWICBitmap_Release(bitmap);
}

static void verify_window_surface(FollowingPage *page)
{
    HWND window = CreateWindowW(L"STATIC", L"AniDesk C renderer test", WS_POPUP,
                                0, 0, 900, 620, NULL, NULL, GetModuleHandleW(NULL), NULL);
    assert(window);
    Graphics graphics;
    assert(graphics_init(&graphics, NULL));
    assert(graphics_window(&graphics, window, 900, 620, 96));
    graphics_begin(&graphics);
    page_render(page, &graphics, 900, 620);
    assert(graphics_end(&graphics));
    assert(SetWindowPos(window, NULL, 0, 0, 1350, 930, SWP_NOACTIVATE | SWP_NOZORDER));
    assert(graphics_window(&graphics, window, 1350, 930, 144));
    graphics_begin(&graphics);
    page_render(page, &graphics, 900, 620);
    assert(graphics_end(&graphics));
    graphics_release(&graphics);
    DestroyWindow(window);
}

// Draw the real controls at 125% using the hit areas from the layout pass.
static void render_strip(FollowingPage *page, Graphics *g, PageAction action, float x, float y, float width)
{
    Rect r = center_hit(page, action, 0).area;
    D2D1_MATRIX_3X2_F view = {._11 = 1.25f, ._22 = 1.25f, ._31 = (x - r.left) * 1.25f, ._32 = (y - r.top) * 1.25f};
    ID2D1RenderTarget_SetTransform(g->target, &view);
    paint_clip(g, box(r.left - 2, r.top - 2, width + 4, 41));
    page_render(page, g, 1440, 900);
    paint_unclip(g);
}

static void preview_controls(FollowingPage *page, const wchar_t *path)
{
    Graphics g;
    IWICBitmap *bitmap = NULL;
    assert(graphics_init(&g, NULL) && graphics_bitmap(&g, 740, THEME_COUNT * 80, &bitmap));
    assert(library_view_load(&page->library, L"", LIBRARY_BACKLOG, true, false));
    graphics_begin(&g);
    for (int i = 0; i < THEME_COUNT; ++i) {
        page->theme = (Theme)i;
        D2D1_MATRIX_3X2_F identity = {._11 = 1, ._22 = 1};
        ID2D1RenderTarget_SetTransform(g.target, &identity);
        paint_fill(&g, box(0, i * 80, 740, 80), page_palette(page->theme)->surface);
        float y = i * 64 + 13;
        page->section = PAGE_FOLLOWING;
        render(page, 1440, 900);
        render_strip(page, &g, ACTION_PREVIOUS, 16, y, 232);
        render_strip(page, &g, ACTION_LINK_MENU, 264, y, 224);
        page->section = PAGE_BACKLOG;
        render(page, 1440, 900);
        render_strip(page, &g, ACTION_LIBRARY_LINKS, 504, y, 72);
    }
    page->section = PAGE_FOLLOWING;
    assert(graphics_end(&g) && graphics_save_png(&g, bitmap, path));
    graphics_release(&g);
    IWICBitmap_Release(bitmap);
}

int wmain(int argc, wchar_t **argv)
{
    assert(SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)));
    Day monday = calendar_day((SYSTEMTIME){.wYear = 2026, .wMonth = 11, .wDay = 30});
    FollowingPage page;
    page_init(&page, monday, THEME_SODA, true);
    page_reload(&page, L"", false);
    assert(page.following.work_count == 3 && page.following.airing_count == 3);
    render(&page, 1440, 690);
    assert(center_hit(&page, ACTION_SHOW_REMINDER, 0).action == ACTION_SHOW_REMINDER);
    PageHit card = center_hit(&page, ACTION_AIRING, 0);
    assert(card.action == ACTION_AIRING && card.index == 0);
    page_select_work(&page, page.following.airings[card.index].work, card.index);
    if (argc == 2) preview_controls(&page, argv[1]);

    for (int theme = 0; theme < THEME_COUNT; ++theme) {
        page.theme = (Theme)theme;
        render(&page, 1440, 690);
        assert(center_hit(&page, ACTION_PLAY, 0).action == ACTION_PLAY);
        assert(center_hit(&page, ACTION_PREVIOUS, 0).action == ACTION_PREVIOUS);
        assert(center_hit(&page, ACTION_NEXT, 0).action == ACTION_NEXT);
        assert(center_hit(&page, ACTION_LINK_MENU, 0).action == ACTION_LINK_MENU);
    }
    render(&page, 1440, 900);
    assert(center_hit(&page, ACTION_ARCHIVE_FOLLOWING, 0).action == ACTION_ARCHIVE_FOLLOWING);
    assert(center_hit(&page, ACTION_UNFOLLOW_WORK, 0).action == ACTION_UNFOLLOW_WORK);
    assert(page_selected_work(&page)->link_count == 2);
    FollowedWork *selected = &page.following.works[page.work];
    selected->link_count = 0;
    render(&page, 1440, 690);
    assert(center_hit(&page, ACTION_PLAY, 0).action == ACTION_PLAY);
    selected->link_count = 2;
    page.link_menu = true;
    render(&page, 1440, 690);
    assert(page_hit_at(&page, 18, 166).action == ACTION_NONE);
    PageHit alternate = center_hit(&page, ACTION_LINK_OPTION, 1);
    assert(alternate.action == ACTION_LINK_OPTION && alternate.index == 1);
    page.link = alternate.index;
    page.link_menu = false;
    page_reload(&page, L"", true);
    assert(page.airing == 0 && page.link == 1);

    render(&page, 900, 620);
    assert(!page.detail_visible && page.max_x > 0 && control(&page, ACTION_PLAY, 0).action == ACTION_NONE);
    page_scroll_track(&page, ACTION_SCROLL_X, page.horizontal_track.right, page.horizontal_track.top);
    assert(page.scroll_x > 0);
    page.detail_preference = 1;
    render(&page, 900, 620);
    assert(page.detail_visible && control(&page, ACTION_DETAIL, 0).action == ACTION_DETAIL);

    page_show_week(&page, L"", monday + 7, false);
    assert(page.following.work_count == 3 && page.following.airing_count == 0);
    page.show_list = true;
    render(&page, 1440, 690);
    assert(center_hit(&page, ACTION_WORK, 2).index == 2);
    page.section = PAGE_SETTINGS;
    render(&page, 1440, 690);
    assert(center_hit(&page, ACTION_THEME, THEME_SAKURA).index == THEME_SAKURA);
    assert(center_hit(&page, ACTION_TOGGLE_REMINDER, 0).action == ACTION_TOGGLE_REMINDER);
    assert(center_hit(&page, ACTION_REMINDER_APPEARANCE, 0).action == ACTION_REMINDER_APPEARANCE);
    page.sample = false;
    render(&page, 900, 575);
    assert(center_hit(&page, ACTION_DATA_OPEN, 0).action == ACTION_DATA_OPEN);
#ifdef ANIDESK_INSTALLED
    assert(center_hit(&page, ACTION_DATA_MOVE, 0).action == ACTION_DATA_MOVE);
#endif
    page.sample = true;
    verify_window_surface(&page);
    page.section = PAGE_SEASON;
    assert(library_view_load(&page.library, L"", LIBRARY_SEASON, true, false));
    render(&page, 1440, 900);
    assert(center_hit(&page, ACTION_NAVIGATE, PAGE_BACKLOG).index == PAGE_BACKLOG);
    assert(center_hit(&page, ACTION_LIBRARY_SELECT, 1).index == 1);
    assert(center_hit(&page, ACTION_LIBRARY_ACTIVATE, 1).index == 1);
    assert(center_hit(&page, ACTION_LIBRARY_ACTIVATE, 2).index == 2);
    assert(center_hit(&page, ACTION_LIBRARY_OPEN_LINK, 0).action == ACTION_LIBRARY_OPEN_LINK);
    library_view_select(&page.library, LIBRARY_SEASON, 2);
    render(&page, 1440, 900);
    assert(center_hit(&page, ACTION_LIBRARY_TOGGLE_FOLLOW, 0).action == ACTION_LIBRARY_TOGGLE_FOLLOW);
    wcscpy(page.library.query, L"月の");
    library_view_filter(&page.library);
    assert(page.library.panes[LIBRARY_SEASON].selected == 1);
    page.library.list = true;
    page.theme = THEME_STARLIGHT;
    render(&page, 900, 620);
    assert(control(&page, ACTION_LIBRARY_SELECT, 0).action == ACTION_NONE);
    assert(center_hit(&page, ACTION_LIBRARY_SELECT, 1).index == 1);
    assert(page.library.fields[FIELD_QUERY].right > page.library.fields[FIELD_QUERY].left);
    page.section = PAGE_BACKLOG;
    assert(library_view_load(&page.library, L"", LIBRARY_BACKLOG, true, false));
    render(&page, 1440, 900);
    assert(center_hit(&page, ACTION_LIBRARY_OPEN_LINK, 0).action == ACTION_LIBRARY_OPEN_LINK);
    assert(control(&page, ACTION_LIBRARY_RESUME, 0).action == ACTION_NONE);
    assert(center_hit(&page, ACTION_LIBRARY_LINKS, 0).action == ACTION_LIBRARY_LINKS);
    assert(center_hit(&page, ACTION_LIBRARY_PROGRESS, 0).action == ACTION_LIBRARY_PROGRESS);
    assert(center_hit(&page, ACTION_LIBRARY_FINISH, 0).action == ACTION_LIBRARY_FINISH);
    page.section = PAGE_ARCHIVE;
    assert(library_view_load(&page.library, L"", LIBRARY_ARCHIVE, true, false));
    assert(!library_rating_dirty(&page.library, library_view_item(&page.library, LIBRARY_ARCHIVE)));
    wcscpy(page.library.rating, L"9.3");
    assert(library_view_load(&page.library, L"", LIBRARY_ARCHIVE, true, true));
    assert(wcscmp(page.library.rating, L"9.3") == 0 && library_rating_dirty(&page.library, library_view_item(&page.library, LIBRARY_ARCHIVE)));
    render(&page, 1440, 900);
    PageHit rating_up = control(&page, ACTION_LIBRARY_STEP, FIELD_RATING * 2 + 1);
    assert(rating_up.area.right - rating_up.area.left >= 36 && rating_up.area.bottom - rating_up.area.top >= 36);
    assert(center_hit(&page, ACTION_LIBRARY_STEP, FIELD_RATING * 2).action == ACTION_LIBRARY_STEP);
    assert(center_hit(&page, ACTION_LIBRARY_SAVE_RATING, 0).action == ACTION_LIBRARY_SAVE_RATING);
    render(&page, 900, 620);
    assert(page.max_detail > 0 && center_hit(&page, ACTION_SCROLL_DETAIL, 0).action == ACTION_SCROLL_DETAIL);
    page_scroll_track(&page, ACTION_SCROLL_DETAIL, page.detail_track.left, page.detail_track.bottom);
    render(&page, 900, 620);
    assert(center_hit(&page, ACTION_LIBRARY_NOTE, 0).action == ACTION_LIBRARY_NOTE);
    assert(center_hit(&page, ACTION_LIBRARY_RESTORE, 0).action == ACTION_LIBRARY_RESTORE);
    library_view_free(&page.library);
    free_following(&page.following);
    CoUninitialize();
    puts("Page tests passed (themes, following views and playback, season filtering, backlog and archive controls, and narrow layout).");
    return 0;
}

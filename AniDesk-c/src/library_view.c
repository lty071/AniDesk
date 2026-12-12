#include "page_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <wctype.h>

bool page_library_kind(PageSection section, LibraryKind *kind)
{
    switch (section) {
    case PAGE_SEASON: *kind = LIBRARY_SEASON; return true;
    case PAGE_BACKLOG: *kind = LIBRARY_BACKLOG; return true;
    case PAGE_ARCHIVE: *kind = LIBRARY_ARCHIVE; return true;
    default: return false;
    }
}

void library_view_today(wchar_t date[16])
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    swprintf(date, 16, L"%04u-%02u-%02u", (unsigned)now.wYear, (unsigned)now.wMonth, (unsigned)now.wDay);
}

void library_view_init(LibraryView *view, Day today)
{
    SYSTEMTIME date = calendar_parts(today);
    view->year = date.wYear;
    view->quarter = (Quarter)((date.wMonth - 1) / 3);
    swprintf(view->year_text, ARRAYSIZE(view->year_text), L"%d", view->year);
    for (int i = 0; i < LIBRARY_COUNT; ++i) view->panes[i].selected = SIZE_MAX;
}

void library_view_free(LibraryView *view)
{
    for (int i = 0; i < LIBRARY_COUNT; ++i) library_free_items(&view->panes[i].data);
    library_free_links(&view->links);
}

const LibraryItem *library_view_item(const LibraryView *view, LibraryKind kind)
{
    const LibraryPane *pane = &view->panes[kind];
    return pane->selected < pane->data.count ? &pane->data.items[pane->selected] : NULL;
}

static void update_fields(LibraryView *view, LibraryKind kind, const LibraryItem *item)
{
    if (kind == LIBRARY_BACKLOG) {
        view->progress[0] = 0;
        if (item && item->episode) swprintf(view->progress, ARRAYSIZE(view->progress), L"%d", item->episode);
    } else if (kind == LIBRARY_ARCHIVE) {
        view->date[0] = view->rating[0] = 0;
        if (item) {
            if (library_date(item->finished, NULL)) wcscpy(view->date, item->finished);
            else library_view_today(view->date);
            if (item->rating >= 0) swprintf(view->rating, ARRAYSIZE(view->rating), L"%.1f", item->rating);
        }
    }
}

bool library_rating_dirty(const LibraryView *view, const LibraryItem *item)
{
    if (!item) return false;
    if (!*view->rating) return item->rating >= 0;
    wchar_t *end;
    double typed = wcstod(view->rating, &end);
    return *end || typed < 0 || typed != item->rating;
}

void library_view_select(LibraryView *view, LibraryKind kind, size_t index)
{
    LibraryPane *pane = &view->panes[kind];
    if (pane->selected == index) return;
    pane->selected = index;
    if (kind == LIBRARY_BACKLOG) library_free_links(&view->links);
    update_fields(view, kind, library_view_item(view, kind));
}

static bool matches(const LibraryItem *item, const wchar_t *query)
{
    return library_contains(item->title, query) || library_contains(item->original, query);
}

static void field_query(const LibraryView *view, wchar_t query[160])
{
    const wchar_t *begin = view->query, *end = begin + wcslen(begin);
    while (begin < end && iswspace(*begin)) ++begin;
    while (end > begin && iswspace(end[-1])) --end;
    wmemcpy(query, begin, (size_t)(end - begin));
    query[end - begin] = 0;
}

void library_view_filter(LibraryView *view)
{
    LibraryPane *pane = &view->panes[LIBRARY_SEASON];
    const LibraryItem *active = library_view_item(view, LIBRARY_SEASON);
    wchar_t query[160];
    field_query(view, query);
    if (active && matches(active, query)) return;
    pane->selected = SIZE_MAX;
    for (size_t i = 0; i < pane->data.count; ++i) {
        if (!matches(&pane->data.items[i], query)) continue;
        pane->selected = i;
        break;
    }
}

void library_view_empty_season(LibraryView *view)
{
    LibraryPane *pane = &view->panes[LIBRARY_SEASON];
    library_free_items(&pane->data);
    *pane = (LibraryPane){.selected = SIZE_MAX};
    view->query[0] = 0;
    swprintf(view->year_text, ARRAYSIZE(view->year_text), L"%d", view->year);
}

static bool sample_items(LibraryKind kind, int year, LibraryItems *items)
{
    static const wchar_t *const titles[] = {L"海风邮局", L"月亮收藏家", L"星图书店", L"晚风食堂", L"雪夜列车", L"周末观察日记"};
    static const wchar_t *const originals[] = {L"海風郵便局", L"月のコレクター", L"星図書店", L"夜風食堂", L"雪夜の列車", L"週末観察日記"};
    for (size_t i = 0; i < ARRAYSIZE(titles); ++i) {
        wchar_t id[32], start[16], finish[16];
        swprintf(id, ARRAYSIZE(id), L"sample:library:%zu", i);
        swprintf(start, ARRAYSIZE(start), L"%04d-10-%02d", year, (int)i + 2);
        swprintf(finish, ARRAYSIZE(finish), L"%04d-%02d-%02d", year, i < 3 ? 11 : 10, 24 - (int)i);
        LibraryItem item = {.id = _wcsdup(id), .title = _wcsdup(titles[i]), .original = _wcsdup(originals[i]),
            .summary = _wcsdup(L"故事从海边的一封迟来信件开始。"), .start = _wcsdup(start), .status = _wcsdup(L"airing"),
            .finished = _wcsdup(finish), .note = _wcsdup(i ? L"" : L"想起那场落在海边的雨，还有窗边没有寄出的信。"),
            .resume = _wcsdup(L""), .cover_url = _wcsdup(L""), .art = 110u + (unsigned)i % 3u, .episode = (int)i * 2,
            .weekday = (int)i, .weekday_estimated = i != 0, .followed = i == 2 && kind == LIBRARY_SEASON,
            .rating = i < 2 ? 8.5 : -1};
        bool ok = item.id && item.title && item.original && item.summary && item.start && item.status && item.finished &&
            item.note && item.resume && item.cover_url && library_append_item(items, &item);
        library_free_item(&item);
        if (!ok) return false;
    }
    return true;
}

bool library_view_load(LibraryView *view, const wchar_t *database, LibraryKind kind, bool sample, bool keep_inputs)
{
    LibraryItems data = {0};
    bool ok = sample ? sample_items(kind, view->year, &data) : library_read(database, kind, view->year, view->quarter, &data);
    if (!ok) { library_free_items(&data); return false; }
    LibraryPane *pane = &view->panes[kind];
    const LibraryItem *old_item = library_view_item(view, kind);
    bool retained = false;
    size_t selection = data.count ? 0 : SIZE_MAX;
    for (size_t i = 0; old_item && i < data.count; ++i) {
        if (wcscmp(old_item->id, data.items[i].id) != 0) continue;
        selection = i;
        retained = true;
        break;
    }
    bool keep_progress = false, keep_date = false, keep_rating = false;
    if (keep_inputs && retained && kind == LIBRARY_BACKLOG) {
        wchar_t value[32] = L"";
        if (old_item->episode) swprintf(value, ARRAYSIZE(value), L"%d", old_item->episode);
        keep_progress = wcscmp(value, view->progress) != 0;
    }
    if (keep_inputs && retained && kind == LIBRARY_ARCHIVE) {
        keep_date = library_date(old_item->finished, NULL) && wcscmp(old_item->finished, view->date) != 0;
        keep_rating = library_rating_dirty(view, old_item);
    }
    wchar_t progress[ARRAYSIZE(view->progress)], date[ARRAYSIZE(view->date)], rating[ARRAYSIZE(view->rating)];
    wcscpy(progress, view->progress);
    wcscpy(date, view->date);
    wcscpy(rating, view->rating);
    library_free_items(&pane->data);
    pane->data = data;
    pane->selected = selection;
    pane->loaded = true;
    update_fields(view, kind, library_view_item(view, kind));
    if (keep_progress) wcscpy(view->progress, progress);
    if (keep_date) wcscpy(view->date, date);
    if (keep_rating) wcscpy(view->rating, rating);
    if (kind == LIBRARY_SEASON) library_view_filter(view);
    if (kind == LIBRARY_BACKLOG) {
        library_free_links(&view->links);
        const LibraryItem *item = library_view_item(view, kind);
        if (!sample && item) library_read_links(database, item->id, &view->links);
    }
    return true;
}

wchar_t *library_view_field(LibraryView *view, LibraryField field, unsigned *capacity)
{
    switch (field) {
    case FIELD_QUERY: *capacity = ARRAYSIZE(view->query); return view->query;
    case FIELD_YEAR: *capacity = ARRAYSIZE(view->year_text); return view->year_text;
    case FIELD_PROGRESS: *capacity = ARRAYSIZE(view->progress); return view->progress;
    case FIELD_DATE: *capacity = ARRAYSIZE(view->date); return view->date;
    case FIELD_RATING: *capacity = ARRAYSIZE(view->rating); return view->rating;
    default: *capacity = 0; return NULL;
    }
}

static void poster_picture(Graphics *g, const Palette *p, Rect rect, const LibraryItem *item)
{
    paint_rounded(g, rect, 8, p->soft, p->soft, 0);
    bool covered = item && ((item->embedded && paint_embedded_picture(g, rect, item->id, 8)) ||
                           paint_picture(g, rect, item->cover_key, item->art, 8, .5f));
    if (!covered && width_of(rect) > 60) paint_text(g, rect, L"暂无封面", p->muted, 12, TEXT_CENTER);
}

static void weekday_text(const FollowingPage *page, const LibraryItem *item, wchar_t text[32])
{
    static const wchar_t *const days[] = {L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"};
    if (item->followed && (item->weekday < 0 || item->weekday_estimated)) {
        for (size_t i = 0; i < page->following.work_count; ++i) {
            const FollowedWork *work = &page->following.works[i];
            if (wcscmp(item->id, work->id) || work->weekday < 0 || work->weekday > 6) continue;
            swprintf(text, 32, L"%ls（放送参考）", days[work->weekday]);
            return;
        }
    }
    if (item->weekday < 0 || item->weekday > 6) wcscpy(text, L"未获取");
    else swprintf(text, 32, L"%ls%ls", days[item->weekday], item->weekday_estimated ? L"（首播推算）" : L"");
}

static const wchar_t *status_text(const LibraryItem *item)
{
    if (_wcsicmp(item->status, L"airing") == 0) return L"放送中（估计）";
    if (_wcsicmp(item->status, L"finished") == 0) return L"已完结（估计）";
    if (_wcsicmp(item->status, L"upcoming") == 0) return L"尚未首播";
    return L"未知";
}

static void short_text(const wchar_t *text, wchar_t *out, size_t capacity)
{
    size_t i = 0;
    for (; text && *text && i + 1 < capacity; ++text) {
        if (!iswspace(*text)) out[i++] = *text;
        else if (i && out[i - 1] != L' ') out[i++] = L' ';
    }
    if (i && (out[i - 1] == L' ' || (out[i - 1] >= 0xd800 && out[i - 1] <= 0xdbff))) --i;
    out[i] = 0;
}

static void poster(FollowingPage *page, Graphics *g, Rect area, Rect clip, LibraryKind kind, size_t index)
{
    const Palette *p = page_palette(page->theme);
    const LibraryPane *pane = &page->library.panes[kind];
    const LibraryItem *item = &pane->data.items[index];
    int hit = add_hit(page, intersection(area, clip), ACTION_LIBRARY_SELECT, index);
    bool active = index == pane->selected || (hit >= 0 && page->focus == hit);
    float x = area.left, y = area.top, width = width_of(area);
    paint_rounded(g, area, 12, p->surface, active ? p->primary : p->border, active ? 2 : 1);
    poster_picture(g, p, box(x + 9, y + 9, width - 18, 192), item);
    if (kind == LIBRARY_ARCHIVE && item->rating >= 0) {
        wchar_t number[16];
        swprintf(number, ARRAYSIZE(number), L"%.1f", item->rating);
        Rect badge = box(area.right - 68, y + 18, 50, 34);
        paint_rounded(g, badge, 8, p->surface, p->border, 0);
        paint_text(g, badge, number, p->text, 18, TEXT_CENTER | TEXT_BOLD);
    }
    paint_text(g, box(x + 14, y + 207, width - 28, 28), item->title, p->text, 16, TEXT_BOLD);
    wchar_t meta[64], desc[181];
    const wchar_t *action;
    if (kind == LIBRARY_SEASON) {
        swprintf(meta, ARRAYSIZE(meta), L"首播 %.10ls", *item->start ? item->start : L"未知");
        weekday_text(page, item, desc);
        action = item->followed ? L"取消追更" : L"+ 追更";
    } else if (kind == LIBRARY_BACKLOG) {
        if (item->episode > 0) swprintf(meta, ARRAYSIZE(meta), L"已看至第 %d 集", item->episode);
        else wcscpy(meta, L"尚未开始");
        short_text(*item->original ? item->original : L"按自己的节奏观看", desc, ARRAYSIZE(desc));
        action = L"内置播放";
    } else {
        swprintf(meta, ARRAYSIZE(meta), L"看完 %.10ls", *item->finished ? item->finished : L"日期未填写");
        short_text(*item->note ? item->note : L"还没有写下感想", desc, ARRAYSIZE(desc));
        action = *item->note ? L"阅读全文 / 编辑" : L"写长篇感想";
    }
    paint_text(g, box(x + 14, y + 240, width - 28, 23), meta, p->muted, 13, 0);
    paint_text(g, box(x + 14, y + 270, width - 28, 23), desc, p->muted, 13, 0);
    Rect cta = box(x + 12, y + 307, width - 24, 34);
    Rect visible = intersection(cta, clip);
    int target = add_hit(page, visible, ACTION_LIBRARY_ACTIVATE, index);
    bool pointed = target >= 0 && (target == page->focus || contains(visible, page->mouse_x, page->mouse_y));
    paint_rounded(g, cta, 7, p->soft, pointed ? p->primary : p->soft, pointed ? 1 : 0);
    paint_text(g, cta, action, p->text, 13, TEXT_CENTER);
}

static float gallery(FollowingPage *page, Graphics *g, Rect area, LibraryKind kind, size_t *shown)
{
    const LibraryPane *pane = &page->library.panes[kind];
    const Palette *p = page_palette(page->theme);
    const float stride = 368, gap = 14;
    int columns = (int)fminf(4, fmaxf(1, floorf(width_of(area) / 225)));
    float card_width = (width_of(area) - gap * (columns - 1)) / columns;
    wchar_t query[160] = L"";
    if (kind == LIBRARY_SEASON) field_query(&page->library, query);
    wchar_t previous_month[8] = L"";
    int column = 0;
    float y = 0;
    *shown = 0;
    for (size_t i = 0; i < pane->data.count; ++i) {
        const LibraryItem *item = &pane->data.items[i];
        if (*query && !matches(item, query)) continue;
        if (kind == LIBRARY_ARCHIVE) {
            wchar_t month[8] = L"?";
            if (library_date(item->finished, NULL)) { wmemcpy(month, item->finished, 7); month[7] = 0; }
            if (wcscmp(month, previous_month) != 0) {
                if (column) y += stride;
                column = 0;
                if (g) {
                    wchar_t label[24] = L"未填写日期";
                    if (wcslen(month) == 7) swprintf(label, ARRAYSIZE(label), L"%.4ls年 %ls月", month, month + 5);
                    paint_text(g, box(area.left, area.top + y - pane->scroll, width_of(area), 24), label, p->text, 16, TEXT_BOLD);
                }
                y += 30;
                wcscpy(previous_month, month);
            }
        }
        Rect rect = box(area.left + column * (card_width + gap), area.top + y - pane->scroll, card_width, 354);
        if (g && rect.bottom > area.top && rect.top < area.bottom) poster(page, g, rect, area, kind, i);
        if (++column == columns) { column = 0; y += stride; }
        ++*shown;
    }
    return y + (column ? stride : 0);
}

static float season_rows(FollowingPage *page, Graphics *g, Rect area, size_t *shown)
{
    const Palette *p = page_palette(page->theme);
    const LibraryPane *pane = &page->library.panes[LIBRARY_SEASON];
    const float height = 66;
    wchar_t query[160];
    field_query(&page->library, query);
    float width = width_of(area);
    float positions[] = {0, width * .30f, width * .51f, width * .66f, width * .82f, width};
    *shown = 0;
    if (g) {
        paint_rounded(g, box(area.left, area.top, width, 36), 8, p->soft, p->border, 0);
        const wchar_t *headers[] = {L"作品", L"原名", L"首播日期", L"状态", L"每周播出"};
        for (size_t i = 0; i < ARRAYSIZE(headers); ++i) {
            paint_text(g, box(area.left + positions[i] + 8, area.top, positions[i + 1] - positions[i] - 12, 36),
                       headers[i], p->text, 13, TEXT_BOLD);
        }
        paint_clip(g, box(area.left, area.top + 38, width, height_of(area) - 38));
    }
    for (size_t i = 0; i < pane->data.count; ++i) {
        const LibraryItem *item = &pane->data.items[i];
        if (!matches(item, query)) continue;
        float y = area.top + 38 + (float)(*shown)++ * height - pane->scroll;
        if (!g || y + height <= area.top + 38 || y >= area.bottom) continue;
        Rect row = box(area.left, y, width, height - 2);
        Rect clip = intersection(row, box(area.left, area.top + 38, width, height_of(area) - 38));
        int hit = add_hit(page, clip, ACTION_LIBRARY_SELECT, i);
        bool selected = pane->selected == i || (hit >= 0 && hit == page->focus);
        paint_rounded(g, row, 6, selected ? p->soft : p->surface, selected ? p->primary : p->border, 1);
        poster_picture(g, p, box(area.left + 7, y + 6, 37, 51), item);
        wchar_t weekday[32];
        weekday_text(page, item, weekday);
        const wchar_t *cells[] = {item->title, item->original, *item->start ? item->start : L"未知", status_text(item), weekday};
        for (size_t c = 0; c < ARRAYSIZE(cells); ++c) {
            float indent = c == 0 ? 50 : 8;
            paint_text(g, box(area.left + positions[c] + indent, y, positions[c + 1] - positions[c] - indent - 3, height),
                       cells[c], p->text, c ? 12 : 13, c ? 0 : TEXT_BOLD);
        }
    }
    if (g) paint_unclip(g);
    return (float)*shown * height;
}

static void step_button(FollowingPage *page, Graphics *g, Rect area, Rect clip,
                        LibraryField field, bool increase, bool enabled)
{
    const Palette *p = page_palette(page->theme);
    Rect visible = intersection(area, clip);
    int hit = enabled ? add_hit(page, visible, ACTION_LIBRARY_STEP, (size_t)field * 2 + increase) : -1;
    bool focused = hit >= 0 && page->focus == hit;
    bool active = hit >= 0 && (focused || contains(visible, page->mouse_x, page->mouse_y));
    paint_rounded(g, area, 8, active ? p->soft : p->alternate, active ? p->primary : p->border, focused ? 2 : 1);
    float x = (area.left + area.right) * .5f, y = (area.top + area.bottom) * .5f;
    unsigned ink = enabled ? p->text : p->muted;
    paint_rounded(g, box(x - 5.5f, y - 1, 11, 2), 1, ink, ink, 0);
    if (increase) paint_rounded(g, box(x - 1, y - 5.5f, 2, 11), 1, ink, ink, 0);
}

static void edit_field(FollowingPage *page, Graphics *g, Rect area, Rect clip, LibraryField field,
                       const wchar_t *value, const wchar_t *placeholder, bool enabled, bool steps)
{
    const Palette *p = page_palette(page->theme);
    Rect visible = intersection(area, clip);
    if (height_of(visible) <= 0) return;
    const float step_width = 38, gap = 5;
    Rect input = area;
    if (steps) {
        step_button(page, g, box(area.left, area.top, step_width, height_of(area)), clip, field, false, enabled);
        step_button(page, g, box(area.right - step_width, area.top, step_width, height_of(area)), clip, field, true, enabled);
        input.left += step_width + gap;
        input.right -= step_width + gap;
    }
    int hit = enabled ? add_hit(page, intersection(input, clip), ACTION_LIBRARY_FIELD, field) : -1;
    paint_rounded(g, input, 8, p->surface, hit >= 0 && hit == page->focus ? p->primary : p->border, 1);
    Rect edit = box(input.left + 9, input.top + 6, width_of(input) - 18, height_of(input) - 12);
    if (enabled && height_of(visible) == height_of(area)) page->library.fields[field] = edit;
    paint_text(g, edit, *value ? value : placeholder, *value ? p->text : p->muted, 13, 0);
}

static void season_header(FollowingPage *page, Graphics *g, Rect view, size_t shown)
{
    const Palette *p = page_palette(page->theme);
    LibraryView *library = &page->library;
    const LibraryItem *item = library_view_item(library, LIBRARY_SEASON);
    float x = view.left, right = view.right;
    page_header(g, p, x, L"本季番剧", L"把这个季节，加入你的追更清单。网络失败时仍可浏览缓存。");
    paint_text(g, box(x, 88, 32, 36), L"年份", p->text, 13, 0);
    edit_field(page, g, box(x + 36, 88, 150, 36), view, FIELD_YEAR, library->year_text, L"年份", true, true);
    paint_text(g, box(x + 196, 88, 33, 36), L"季度", p->text, 13, 0);
    button(page, g, box(x + 231, 88, 70, 36), view, quarter_label(library->quarter), ACTION_LIBRARY_SEASON, 0, false, false);
    button(page, g, box(x + 307, 88, 82, 36), view, L"刷新目录",
           ACTION_LIBRARY_REFRESH, 0, true, false);
    button(page, g, box(right - 199, 88, 82, 36), view, library->list ? L"切换海报" : L"切换列表",
           ACTION_LIBRARY_LIST, 0, false, false);
    button(page, g, box(right - 110, 88, 110, 36), view, item && item->followed ? L"取消追更" : L"追更选中作品",
           item ? ACTION_LIBRARY_TOGGLE_FOLLOW : ACTION_NONE, 0, false, false);
    float search_width = width_of(view) - 170;
    edit_field(page, g, box(x, 130, search_width, 36), view, FIELD_QUERY, library->query,
               L"搜索当前季度番剧（中文名 / 原名）", true, false);
    if (*library->query) {
        library->fields[FIELD_QUERY].right -= 28;
        button(page, g, box(x + search_width - 30, 134, 26, 28), view, L"×",
               ACTION_LIBRARY_CLEAR, FIELD_QUERY, false, false);
    }
    wchar_t caption[64];
    swprintf(caption, ARRAYSIZE(caption), L"找到 %zu 部 / 本季共 %zu 部", shown, library->panes[LIBRARY_SEASON].data.count);
    paint_text(g, box(x + search_width + 8, 130, 160, 36), caption, p->muted, 13, 0);
}

static void collections_header(FollowingPage *page, Graphics *g, Rect view, LibraryKind kind)
{
    const Palette *p = page_palette(page->theme);
    bool backlog = kind == LIBRARY_BACKLOG;
    page_header(g, p, view.left, backlog ? L"补番列表" : L"已看仓库",
                backlog ? L"不赶放送，按自己的节奏继续。" : L"看过的故事，留下一页回忆。");
    if (backlog) {
        wchar_t caption[80];
        swprintf(caption, ARRAYSIZE(caption), L"%zu 部待续的故事 · 观看进度保存在本机", page->library.panes[kind].data.count);
        paint_text(g, box(view.left, 83, 460, 23), caption, p->muted, 13, 0);
        button(page, g, box(view.right - 292, 32, 95, 37), view, L"浏览器扩展", ACTION_LIBRARY_CONNECT, 0, false, false);
    }
    button(page, g, box(view.right - 190, 32, 82, 37), view, backlog ? L"搜索老番" : L"搜索添加",
           ACTION_LIBRARY_SEARCH, 0, false, false);
    button(page, g, box(view.right - 102, 32, 102, 37), view, L"＋ 手动添加", ACTION_LIBRARY_MANUAL, 0, true, false);
}

static void season_detail(FollowingPage *page, Graphics *g, Rect inner, Rect clip, const LibraryItem *item)
{
    const Palette *p = page_palette(page->theme);
    float x = inner.left, y = inner.top, w = width_of(inner);
    poster_picture(g, p, box(x, y, w, 150), item);
    paint_text(g, box(x, y + 160, w, 46), item ? item->title : L"选择一部作品", p->text, 22, TEXT_BOLD | TEXT_WRAP);
    button(page, g, box(x, y + 210, w, 36), clip, L"内置播放", item ? ACTION_LIBRARY_OPEN_LINK : ACTION_NONE, 0, item != NULL, false);
    if (item) {
        wchar_t meta[440], weekday[32], summary[401];
        weekday_text(page, item, weekday);
        swprintf(meta, ARRAYSIZE(meta), L"原名  %.230ls\n\n首播  %.10ls\n\n每周播出  %ls\n\n状态  %ls",
            *item->original ? item->original : L"暂无", *item->start ? item->start : L"未知", weekday, status_text(item));
        short_text(item->summary, summary, ARRAYSIZE(summary));
        paint_text(g, box(x, y + 254, w, 147), meta, p->muted, 13, TEXT_TOP | TEXT_WRAP);
        paint_text(g, box(x, y + 402, w, inner.bottom - y - 445), *summary ? summary : L"暂无作品简介。", p->muted, 13, TEXT_TOP | TEXT_WRAP);
    } else {
        paint_text(g, box(x, y + 254, w, 44), L"点击海报查看作品信息。", p->muted, 13, TEXT_TOP | TEXT_WRAP);
    }
    button(page, g, box(x, inner.bottom - 36, w, 36), clip, item && item->followed ? L"取消追更" : L"开始追更",
           item ? ACTION_LIBRARY_TOGGLE_FOLLOW : ACTION_NONE, 0, item && !item->followed, false);
}

static void backlog_detail(FollowingPage *page, Graphics *g, Rect inner, Rect clip, const LibraryItem *item)
{
    const Palette *p = page_palette(page->theme);
    LibraryView *library = &page->library;
    float x = inner.left, y = inner.top, w = width_of(inner);
    const LibraryLink *first = library->links.count ? &library->links.items[0] : NULL;
    bool resume = item && item->resume && *item->resume;
    poster_picture(g, p, box(x, y, w, 150), item);
    paint_text(g, box(x, y + 155, w, 28), item ? item->title : L"选择一部作品", p->text, 16, TEXT_BOLD);
    button(page, g, box(x, y + 187, w - 79, 36), clip, L"内置播放",
           item ? ACTION_LIBRARY_OPEN_LINK : ACTION_NONE, 0, item != NULL, false);
    button(page, g, box(x + w - 72, y + 187, 72, 36), clip, L"更多", item ? ACTION_LIBRARY_LINKS : ACTION_NONE, 0, false, false);
    if (item) paint_text(g, box(x, y + 227, w, 24), first ? first->name : L"播放时从 AGE 查找片源", p->muted, 13, 0);
    paint_text(g, box(x, y + 263, w, 25), L"已看至", p->text, 14, TEXT_BOLD);
    edit_field(page, g, box(x, y + 290, w, 37), clip, FIELD_PROGRESS, library->progress, L"尚未开始", item != NULL, true);
    float half = (w - 8) / 2;
    button(page, g, box(x, y + 335, half, 37), clip, L"保存进度", item ? ACTION_LIBRARY_PROGRESS : ACTION_NONE, 0, false, false);
    button(page, g, box(x + half + 8, y + 335, half, 37), clip, L"看完下一集 +1",
           item ? ACTION_LIBRARY_NEXT_EPISODE : ACTION_NONE, 0, item != NULL, false);
    paint_text(g, box(x, y + 378, w, 38), L"0 表示尚未开始。进度可随时向前或向后调整。", p->muted, 13, TEXT_WRAP);
    wchar_t status[100] = L"尚无观看记录";
    if (resume) {
        if (item->complete) swprintf(status, ARRAYSIZE(status), L"上次观看第 %d 集 · 已看完", item->resume_episode);
        else swprintf(status, ARRAYSIZE(status), L"上次观看第 %d 集 · 看到 %02d:%02d · 未标记看完",
                      item->resume_episode, item->seconds / 60, item->seconds % 60);
    }
    paint_text(g, box(x, y + 418, w, 32), status, p->muted, 13, TEXT_WRAP);
    if (resume) button(page, g, box(x, y + 455, w, 36), clip, L"继续上次观看", ACTION_LIBRARY_RESUME, 0, false, false);
    float last = inner.bottom - 36;
    button(page, g, box(x, last - 78, w, 36), clip, L"已看完，移入已看仓库", item ? ACTION_LIBRARY_FINISH : ACTION_NONE, 0, false, false);
    paint_text(g, box(x, last - 38, w, 30), L"由你确认看完，再记录评分和感想。", p->muted, 12, TEXT_WRAP);
    button(page, g, box(x, last, w, 36), clip, L"从补番列表移除", item ? ACTION_LIBRARY_REMOVE : ACTION_NONE, 0, false, false);
}

static void archive_detail(FollowingPage *page, Graphics *g, Rect inner, Rect clip, const LibraryItem *item)
{
    const Palette *p = page_palette(page->theme);
    LibraryView *library = &page->library;
    float x = inner.left, y = inner.top, w = width_of(inner);
    poster_picture(g, p, box(x, y, w, 150), item);
    paint_text(g, box(x, y + 155, w, 27), item ? item->title : L"选择一部作品", p->text, 16, TEXT_BOLD);
    paint_text(g, box(x, y + 188, w, 25), L"看完日期", p->text, 14, TEXT_BOLD);
    edit_field(page, g, box(x, y + 218, w - 122, 37), clip, FIELD_DATE, library->date, L"YYYY-MM-DD", item != NULL, false);
    button(page, g, box(x + w - 117, y + 218, 37, 37), clip, L"日历", item ? ACTION_LIBRARY_DATE : ACTION_NONE, 0, false, false);
    button(page, g, box(x + w - 73, y + 218, 73, 37), clip, L"保存日期", item ? ACTION_LIBRARY_SAVE_DATE : ACTION_NONE, 0, false, false);
    paint_text(g, box(x, y + 267, w, 25), L"我的评分 · 10 分制", p->text, 14, TEXT_BOLD);
    edit_field(page, g, box(x, y + 300, w, 39), clip, FIELD_RATING, library->rating, L"未评分", item != NULL, true);
    bool unsaved = library_rating_dirty(library, item);
    paint_text(g, box(x, y + 347, w - 147, 36), unsaved ? L"尚未保存" : L"", p->muted, 12, 0);
    button(page, g, box(x + w - 146, y + 347, 62, 36), clip, L"清空",
           item && *library->rating ? ACTION_LIBRARY_CLEAR : ACTION_NONE, FIELD_RATING, false, false);
    button(page, g, box(x + w - 78, y + 347, 78, 36), clip, L"保存评分",
           unsaved ? ACTION_LIBRARY_SAVE_RATING : ACTION_NONE, 0, unsaved, false);
    paint_text(g, box(x, y + 391, w, 25), L"观后感", p->text, 14, TEXT_BOLD);
    wchar_t preview[72];
    short_text(item ? item->note : L"", preview, ARRAYSIZE(preview));
    const wchar_t *note = *preview ? preview : item ? L"还没有感想。" : L"添加作品后，在这里打开完整感想。";
    paint_text(g, box(x, y + 421, w, 48), note, p->muted, 13, TEXT_TOP | TEXT_WRAP);
    button(page, g, box(x, y + 475, w, 37), clip, *preview ? L"阅读全文 / 编辑感想" : L"写长篇感想",
           item ? ACTION_LIBRARY_NOTE : ACTION_NONE, 0, item != NULL, false);
    paint_text(g, box(x, y + 518, w, 25), L"支持全屏写作 · Ctrl+S 保存", p->muted, 12, 0);
    float half = (w - 10) / 2;
    button(page, g, box(x, y + 559, half, 36), clip, L"恢复追更", item ? ACTION_LIBRARY_RESTORE : ACTION_NONE, 0, false, false);
    button(page, g, box(x + half + 10, y + 559, half, 36), clip, L"删除记录", item ? ACTION_LIBRARY_REMOVE : ACTION_NONE, 0, false, false);
}

void library_view_render(FollowingPage *page, Graphics *g, Rect view, LibraryKind kind)
{
    LibraryView *library = &page->library;
    LibraryPane *pane = &library->panes[kind];
    const Palette *p = page_palette(page->theme);
    bool wide = width_of(view) >= 960;
    float detail_width = kind == LIBRARY_BACKLOG ? (wide ? 320 : 284) :
                         kind == LIBRARY_ARCHIVE ? (wide ? 302 : 250) : (wide ? 285 : 244);
    float top = kind == LIBRARY_SEASON ? 173 : kind == LIBRARY_BACKLOG ? 108 : 88;
    float height = fmaxf(120, view.bottom - top - 25);
    page->board = box(view.left, top, width_of(view) - detail_width - 16, height);
    page->detail = box(view.right - detail_width, top, detail_width, height);
    Rect cards = box(page->board.left + 1, top + 1, width_of(page->board) - 13, height - 2);
    bool list = kind == LIBRARY_SEASON && library->list;
    size_t shown;
    float full = list ? season_rows(page, NULL, cards, &shown) : gallery(page, NULL, cards, kind, &shown);
    page->max_x = 0;
    page->max_y = fmaxf(0, full + (list ? 38 : 0) - height_of(cards));
    pane->scroll = clamp_offset(pane->scroll, page->max_y);
    if (kind == LIBRARY_SEASON) season_header(page, g, view, shown);
    else collections_header(page, g, view, kind);
    paint_clip(g, page->board);
    if (list) season_rows(page, g, cards, &shown);
    else gallery(page, g, cards, kind, &shown);
    if (shown == 0) {
        const wchar_t *empty = kind == LIBRARY_SEASON ? (*library->query ? L"当前季度未找到匹配作品。" : L"暂无该季度的作品。可点击「刷新目录」。") :
                               kind == LIBRARY_BACKLOG ? L"这里还没有待补的作品。可搜索老番或手动添加。" :
                               L"这里还没有已看的作品。可搜索添加或从补番列表移入。";
        paint_text(g, box(cards.left + 4, cards.top + (list ? 48 : 3), width_of(cards) - 8, 45), empty, p->muted, 13, TEXT_WRAP);
    }
    paint_unclip(g);
    page->vertical_track = box(page->board.right - 7, top, 7, height);
    scroll_bar(page, g, page->vertical_track, ACTION_SCROLL_Y, pane->scroll, page->max_y);

    float minimum = kind == LIBRARY_SEASON ? 574 : kind == LIBRARY_BACKLOG ? 668 : 637;
    page->max_detail = fmaxf(0, minimum - height);
    pane->detail_scroll = clamp_offset(pane->detail_scroll, page->max_detail);
    float pad = 16;
    Rect inner = box(page->detail.left + pad, top + pad - pane->detail_scroll,
                     detail_width - 2 * pad, fmaxf(height, minimum) - 2 * pad);
    Rect clip = box(page->detail.left + 1, top + 1, detail_width - 2, height - 2);
    paint_rounded(g, page->detail, 12, p->surface, p->border, 1);
    paint_clip(g, clip);
    const LibraryItem *item = library_view_item(library, kind);
    if (kind == LIBRARY_SEASON) season_detail(page, g, inner, clip, item);
    else if (kind == LIBRARY_BACKLOG) backlog_detail(page, g, inner, clip, item);
    else archive_detail(page, g, inner, clip, item);
    paint_unclip(g);
    page->detail_track = box(page->detail.right - 7, top + 4, 5, height - 8);
    scroll_bar(page, g, page->detail_track, ACTION_SCROLL_DETAIL, pane->detail_scroll, page->max_detail);
}

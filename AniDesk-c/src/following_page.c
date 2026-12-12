#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <string.h>

#include "page_ui.h"

static const Palette palettes[THEME_COUNT] = {
    {L"soda", L"夏日汽水", L"晴空、薄荷与一整个夏天的期待。",
     0xf0f7fd, 0xffffff, 0x193450, 0x65788e, 0x007b84, 0x88bcea, 0xe0f1f8, 0xcddfeb,
     0xeaf4fc, 0xf5faff, 0xffffff, 0xdeeff6},
    {L"starlight", L"星空放映室", L"深蓝夜空，让今晚的故事慢慢展开。",
     0x131829, 0x20283f, 0xedf0ff, 0xacb6d1, 0xb8a4ff, 0x799ce9, 0x353957, 0x404969,
     0x192037, 0x252e48, 0x151427, 0x34364e},
    {L"sakura", L"樱花日常", L"奶白与樱粉，收藏每一份心动。",
     0xfff6f8, 0xffffff, 0x382d3b, 0x786778, 0xb44069, 0xad8dcc, 0xf9e3ec, 0xead8e2,
     0xfffafd, 0xfff5f8, 0xffffff, 0xf7e6ed}
};

static const wchar_t *const weekdays[] = {L"周一", L"周二", L"周三", L"周四", L"周五", L"周六", L"周日"};
static const float sidebar_width = 178;
static const float footer_height = 23;
static const float column_gap = 8;
static const float minimum_board = 868;

const Palette *page_palette(Theme theme)
{
    return &palettes[theme];
}

const wchar_t *theme_key(Theme theme)
{
    return palettes[theme].key;
}

bool parse_theme(const wchar_t *key, Theme *theme)
{
    for (int index = 0; index < THEME_COUNT; ++index) {
        if (wcscmp(key, palettes[index].key) == 0) {
            *theme = (Theme)index;
            return true;
        }
    }
    return false;
}

float width_of(Rect rect) { return rect.right - rect.left; }
float height_of(Rect rect) { return rect.bottom - rect.top; }

float clamp_offset(float value, float limit)
{
    return fminf(fmaxf(value, 0), fmaxf(limit, 0));
}

bool contains(Rect rect, float x, float y)
{
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

Rect intersection(Rect first, Rect second)
{
    return (Rect){fmaxf(first.left, second.left), fmaxf(first.top, second.top),
                  fminf(first.right, second.right), fminf(first.bottom, second.bottom)};
}

void page_init(FollowingPage *page, Day today, Theme theme, bool sample)
{
    *page = (FollowingPage){ .today = today, .monday = calendar_monday(today), .tracking_this_week = true,
        .theme = theme, .saved_theme = theme, .section = PAGE_FOLLOWING, .sample = sample, .detail_preference = -1,
        .reminder_enabled = true, .work = SIZE_MAX, .airing = SIZE_MAX, .mouse_x = -1, .mouse_y = -1, .focus = -1 };
    library_view_init(&page->library, today);
}

const FollowedWork *page_selected_work(const FollowingPage *page)
{
    return page->work < page->following.work_count ? &page->following.works[page->work] : NULL;
}

void page_select_work(FollowingPage *page, size_t work, size_t airing)
{
    if (page->work != work || page->airing != airing) page->detail_scroll = 0;
    if (page->work != work) page->link = 0;
    page->work = work;
    page->airing = airing;
    page->link_menu = false;
}

void page_reload(FollowingPage *page, const wchar_t *database, bool refresh_notice)
{
    Following loaded = {0};
    ScheduleStatus status = page->sample
        ? (sample_following(page->monday, page->today, &loaded) ? SCHEDULE_OK : SCHEDULE_UNREADABLE)
        : load_following(database, page->monday, &loaded);
    const FollowedWork *previous = page_selected_work(page);
    const Airing *old_airing = page->airing < page->following.airing_count ? &page->following.airings[page->airing] : NULL;
    const wchar_t *url = previous && page->link < previous->link_count ? previous->links[page->link].url : NULL;
    size_t work = SIZE_MAX;
    size_t airing = SIZE_MAX;
    size_t link = 0;
    if (previous) {
        for (size_t index = 0; index < loaded.work_count; ++index) {
            if (wcscmp(previous->id, loaded.works[index].id) == 0) {
                work = index;
                break;
            }
        }
    }
    if (work < loaded.work_count && old_airing) {
        for (size_t index = 0; index < loaded.airing_count; ++index) {
            Airing *candidate = &loaded.airings[index];
            if (candidate->work == work && candidate->day == old_airing->day && candidate->episode == old_airing->episode &&
                wcscmp(candidate->time, old_airing->time) == 0) {
                airing = index;
                break;
            }
        }
    }
    if (work < loaded.work_count && url) {
        for (size_t index = 0; index < loaded.works[work].link_count; ++index) {
            if (wcscmp(loaded.works[work].links[index].url, url) == 0) {
                link = index;
                break;
            }
        }
    }
    free_following(&page->following);
    page->following = loaded;
    page->status = status;
    page->work = work;
    page->airing = airing;
    page->link = link;
    page->link_menu = false;
    page->focus = -1;
    if (refresh_notice && status == SCHEDULE_OK) page->notice = L"已刷新本地日程";
}

void page_show_week(FollowingPage *page, const wchar_t *database, Day monday, bool tracking)
{
    Day last = calendar_day((SYSTEMTIME){ .wYear = 9999, .wMonth = 12, .wDay = 31 });
    if (monday < 0 || monday > last - 6) return;
    page->monday = monday;
    page->tracking_this_week = tracking;
    page->scroll_x = 0;
    page->scroll_y = 0;
    page_reload(page, database, false);
}

int add_hit(FollowingPage *page, Rect rect, PageAction action, size_t index)
{
    if (action == ACTION_NONE || width_of(rect) <= 0 || height_of(rect) <= 0 || page->hit_count >= ARRAYSIZE(page->hits)) return -1;
    size_t slot = page->hit_count++;
    page->hits[slot] = (PageHit){rect, action, index};
    return (int)slot;
}

static unsigned blend(unsigned first, unsigned second, unsigned percent)
{
    unsigned result = 0;
    for (unsigned shift = 0; shift <= 16; shift += 8) {
        unsigned a = (first >> shift) & 255;
        unsigned b = (second >> shift) & 255;
        result |= ((a * (100 - percent) + b * percent) / 100) << shift;
    }
    return result;
}

void button(FollowingPage *page, Graphics *graphics, Rect rect, Rect clip, const wchar_t *label,
                   PageAction action, size_t index, bool primary, bool selected)
{
    const Palette *p = &palettes[page->theme];
    Rect visible = intersection(rect, clip);
    if (width_of(visible) <= 0 || height_of(visible) <= 0) return;
    int hit = add_hit(page, visible, action, index);
    bool hot = hit >= 0 && contains(visible, page->mouse_x, page->mouse_y);
    bool focused = hit >= 0 && page->focus == hit;
    unsigned fill = primary ? p->primary : selected || hot ? p->soft : p->surface;
    unsigned line = primary || selected || focused ? p->primary : p->border;
    unsigned ink = primary ? p->primary_text : action == ACTION_NONE ? p->muted : p->text;
    if (hot && primary) fill = blend(fill, p->surface, 12);
    paint_rounded(graphics, rect, 8, fill, line, focused ? 2 : 1);
    unsigned icon = hot || focused ? p->primary : ink;
    if (action == ACTION_PREVIOUS || action == ACTION_NEXT) {
        paint_chevron(graphics, rect, action == ACTION_PREVIOUS ? CHEVRON_LEFT : CHEVRON_RIGHT, 12, icon);
        return;
    }
    if (action == ACTION_LIBRARY_LINKS) {
        paint_chevron(graphics, box(rect.right - 26, rect.top, 20, height_of(rect)), CHEVRON_DOWN, 9, icon);
        rect.right -= 18;
    }
    paint_text(graphics, rect, label, ink, 13, TEXT_CENTER | (primary ? TEXT_BOLD : 0));
}

static void artwork(FollowingPage *page, Graphics *graphics, Rect rect, unsigned resource)
{
    const Palette *p = &palettes[page->theme];
    paint_fill(graphics, rect, p->sidebar);
    if (paint_picture(graphics, rect, NULL, resource, 0, 1)) {
        float height = fminf(110, height_of(rect) / 3);
        paint_gradient(graphics, box(rect.left, rect.top, width_of(rect), height), p->sidebar, p->sidebar, true, 0);
    }
}

static void sidebar(FollowingPage *page, Graphics *graphics, float height)
{
    const Palette *p = &palettes[page->theme];
    const wchar_t *const navigation[] = {L"本季番剧", L"我的追更", L"补番列表", L"已看仓库", L"设置"};
    float bottom = height - footer_height;
    paint_fill(graphics, box(0, 0, sidebar_width, bottom), p->sidebar);
    artwork(page, graphics, box(0, 258, sidebar_width, fmaxf(1, bottom - 346)), 110 + page->theme);
    paint_text(graphics, box(16, 19, 148, 39), L"AniDesk", p->primary, 28, TEXT_BOLD);
    paint_text(graphics, box(16, 61, 140, 23), L"桌面追番", p->muted, 13, 0);
    for (size_t index = 0; index < ARRAYSIZE(navigation); ++index) {
        float y = index == 4 ? bottom - 84 : 111 + 50 * (float)index;
        Rect area = box(16, y, 145, 44);
        int hit = add_hit(page, area, ACTION_NAVIGATE, index);
        bool selected = index == (size_t)page->section;
        if (selected) paint_rounded(graphics, area, 10, p->primary, p->primary, page->focus == hit ? 2 : 0);
        else if (hit >= 0 && (page->focus == hit || contains(area, page->mouse_x, page->mouse_y))) {
            paint_rounded(graphics, area, 10, p->soft, p->primary, page->focus == hit ? 1 : 0);
        }
        paint_text(graphics, box(29, y, 120, 44), navigation[index], selected ? p->primary_text : p->text,
                   14, selected ? TEXT_BOLD : 0);
    }
#ifdef ANIDESK_INSTALLED
    const wchar_t *edition = L"安装版 · 本地保存";
#else
    const wchar_t *edition = L"便携版 · 本地保存";
#endif
    paint_text(graphics, box(16, bottom - 39, 151, 25), edition, p->muted, 13, 0);
}

void page_header(Graphics *graphics, const Palette *p, float x, const wchar_t *title, const wchar_t *description)
{
    paint_text(graphics, box(x, 22, 450, 40), title, p->text, 28, TEXT_BOLD);
    paint_text(graphics, box(x, 62, 495, 23), description, p->muted, 13, 0);
}

static void cover(Graphics *graphics, const Palette *p, Rect rect, const FollowedWork *work)
{
    paint_rounded(graphics, rect, 8, p->soft, p->border, 0);
    bool painted = work && ((work->embedded_cover && paint_embedded_picture(graphics, rect, work->id, 8)) ||
                            paint_picture(graphics, rect, work->cover_key, work->art, 8, .5f));
    if (!painted) {
        if (width_of(rect) >= 70) paint_text(graphics, rect, L"暂无封面", p->muted, 12, TEXT_CENTER);
    }
}

static void episode_label(const Airing *entry, wchar_t label[32])
{
    if (entry->pending) wcscpy(label, L"Bangumi 星期参考");
    else if (entry->estimated) wcscpy(label, L"预计 · bangumi-data");
    else if (entry->manual || entry->episode <= 0) wcscpy(label, L"手动时间");
    else swprintf(label, 32, L"第 %d 集", entry->episode);
}

static void episode_card(FollowingPage *page, Graphics *graphics, Rect rect, size_t index)
{
    if (height_of(intersection(rect, page->board)) <= 0 || width_of(intersection(rect, page->board)) <= 0) return;
    const Palette *p = &palettes[page->theme];
    const Airing *entry = &page->following.airings[index];
    const FollowedWork *work = &page->following.works[entry->work];
    int hit = add_hit(page, intersection(rect, page->board), ACTION_AIRING, index);
    bool selected = page->airing == index || (hit >= 0 && page->focus == hit);
    bool hover = hit >= 0 && contains(page->hits[hit].area, page->mouse_x, page->mouse_y);
    paint_rounded(graphics, rect, 10, hover && !selected ? blend(p->surface, p->soft, 34) : p->surface,
                  selected ? p->primary : p->border, selected ? 2 : 1);
    float x = rect.left;
    float y = rect.top;
    float width = width_of(rect);
    cover(graphics, p, box(x + 8, y + 8, width - 16, 110), work);
    paint_text(graphics, box(x + 10, y + 123, width - 20, 23), entry->pending ? L"时间待定" : entry->time, p->text, 14, 0);
    paint_text(graphics, box(x + 10, y + 150, width - 20, 44), work->title, p->text, 14, TEXT_BOLD | TEXT_TOP | TEXT_WRAP);
    wchar_t episode[32];
    episode_label(entry, episode);
    paint_text(graphics, box(x + 10, y + 194, width - 20, 20), episode, p->muted, 12, 0);
    paint_text(graphics, box(x + 10, y + 216, width - 20, 18),
               entry->pending ? L"仅供参考" : entry->aired ? L"时间已到" : L"预计更新", p->text, 12, 0);
}

void scroll_bar(FollowingPage *page, Graphics *graphics, Rect track, PageAction action, float value, float maximum)
{
    if (maximum <= 0) return;
    const Palette *p = &palettes[page->theme];
    bool horizontal = action == ACTION_SCROLL_X;
    float span = horizontal ? width_of(track) : height_of(track);
    float thumb_size = fmaxf(24, span * span / (span + maximum));
    float offset = (span - thumb_size) * value / maximum;
    Rect thumb = horizontal ? box(track.left + offset, track.top, thumb_size, height_of(track))
                            : box(track.left, track.top + offset, width_of(track), thumb_size);
    paint_rounded(graphics, track, 4, p->alternate, p->alternate, 0);
    paint_rounded(graphics, thumb, 4, p->border, p->border, 0);
    add_hit(page, track, action, 0);
}

static void week_board(FollowingPage *page, Graphics *graphics)
{
    const Palette *p = &palettes[page->theme];
    const float stride = 253;
    int counts[7] = {0};
    for (size_t index = 0; index < page->following.airing_count; ++index) {
        Airing *entry = &page->following.airings[index];
        counts[entry->day - page->monday]++;
    }
    int longest = 0;
    for (int day = 0; day < 7; ++day) if (counts[day] > longest) longest = counts[day];

    Rect inner = page->board;
    float display_width = width_of(inner) - 4;
    float content_width = fmaxf(minimum_board, display_width);
    page->max_x = content_width - display_width;
    if (page->max_x > 0) inner.bottom -= 13;
    float content_height = fmaxf(height_of(inner) - 4, 79 + stride * (float)longest);
    page->max_y = fmaxf(0, content_height - height_of(inner) + 4);
    if (page->max_y > 0) {
        inner.right -= 12;
        display_width -= 12;
        content_width = fmaxf(minimum_board, display_width);
        page->max_x = content_width - display_width;
    }
    page->scroll_x = clamp_offset(page->scroll_x, page->max_x);
    page->scroll_y = clamp_offset(page->scroll_y, page->max_y);
    Rect saved = page->board;
    page->board = inner;
    paint_clip(graphics, inner);
    float column_width = (content_width - 6 * column_gap) / 7;
    for (int day = 0; day < 7; ++day) {
        float x = inner.left + (column_width + column_gap) * (float)day - page->scroll_x;
        float y = inner.top - page->scroll_y;
        Rect column = box(x, y, column_width, content_height);
        if (width_of(intersection(column, inner)) <= 0) continue;
        paint_rounded(graphics, column, 10, blend(p->alternate, p->gradient_end, 12), p->border, 1);
        bool today = page->monday + day == page->today;
        Rect header = box(x + 6, y + 11, column_width - 12, 56);
        if (today) paint_rounded(graphics, header, 7, p->soft, p->soft, 0);
        SYSTEMTIME date = calendar_parts(page->monday + day);
        wchar_t text[32];
        swprintf(text, ARRAYSIZE(text), today ? L"%ls\n%02u · 今天" : L"%ls\n%02u", weekdays[day], (unsigned)date.wDay);
        paint_text(graphics, header, text, today ? p->primary : p->text, 16, TEXT_CENTER | TEXT_BOLD);
        if (!counts[day]) paint_text(graphics, box(x, y + 77, column_width, 64), L"暂无日程", p->muted, 13, TEXT_CENTER);
        int row = 0;
        for (size_t index = 0; index < page->following.airing_count; ++index) {
            if (page->following.airings[index].day == page->monday + day) {
                episode_card(page, graphics, box(x + 6, y + 77 + stride * (float)row, column_width - 12, 244), index);
                ++row;
            }
        }
    }
    paint_unclip(graphics);
    page->board = saved;
    page->horizontal_track = box(saved.left, saved.bottom - 9, width_of(inner) - 4, 8);
    page->vertical_track = box(saved.right - 8, saved.top, 8, height_of(inner) - 4);
    scroll_bar(page, graphics, page->horizontal_track, ACTION_SCROLL_X, page->scroll_x, page->max_x);
    scroll_bar(page, graphics, page->vertical_track, ACTION_SCROLL_Y, page->scroll_y, page->max_y);
}

static void work_list(FollowingPage *page, Graphics *graphics)
{
    const Palette *p = &palettes[page->theme];
    const float row_height = 46;
    const float header_height = 40;
    Rect board = page->board;
    paint_rounded(graphics, board, 12, p->surface, p->border, 1);
    Rect rows = box(board.left + 1, board.top + header_height, width_of(board) - 2, height_of(board) - header_height - 1);
    page->max_x = 0;
    page->max_y = fmaxf(0, (float)page->following.work_count * row_height - height_of(rows));
    page->scroll_y = clamp_offset(page->scroll_y, page->max_y);
    if (page->max_y > 0) rows.right -= 12;
    float rows_width = width_of(rows);
    const float positions[] = {0, .34f, .53f, .69f, .88f, 1};
    const wchar_t *const headings[] = {L"作品", L"下一集", L"每周播出", L"默认地址", L"匹配"};
    for (size_t index = 0; index < ARRAYSIZE(headings); ++index) {
        float left = rows.left + rows_width * positions[index];
        float span = rows_width * (positions[index + 1] - positions[index]);
        paint_text(graphics, box(left + 12, board.top, span - 16, header_height), headings[index], p->text, 13, TEXT_BOLD);
    }
    paint_clip(graphics, rows);
    for (size_t index = (size_t)(page->scroll_y / row_height); index < page->following.work_count; ++index) {
        float y = rows.top + (float)index * row_height - page->scroll_y;
        if (y >= rows.bottom) break;
        Rect row = box(rows.left, y, rows_width, row_height);
        const FollowedWork *work = &page->following.works[index];
        int hit = add_hit(page, intersection(row, rows), ACTION_WORK, index);
        bool selected = index == page->work || (hit >= 0 && page->focus == hit);
        paint_fill(graphics, row, selected || contains(intersection(row, rows), page->mouse_x, page->mouse_y)
                                    ? p->soft : index % 2 ? p->alternate : p->surface);
        bool has_cover = work->art || work->cover_key[0] || work->embedded_cover;
        if (has_cover) {
            Rect image = box(row.left + 11, y + 9, 25, 28);
            if (!work->embedded_cover || !paint_embedded_picture(graphics, image, work->id, 4)) {
                paint_picture(graphics, image, work->cover_key, work->art, 4, .5f);
            }
        }
        const wchar_t *const texts[] = {work->title, work->next_time[0] ? work->next_time : L"暂无后续日程",
            work->weekday >= 0 && work->weekday <= 6 ? weekdays[(work->weekday + 6) % 7] : L"未获取",
            work->link_count ? work->links[0].name : L"尚未添加", work->matched ? L"已匹配" : L"未匹配"};
        for (size_t column = 0; column < ARRAYSIZE(texts); ++column) {
            float padding = column == 0 && has_cover ? 44 : 12;
            float left = row.left + rows_width * positions[column];
            float span = rows_width * (positions[column + 1] - positions[column]);
            paint_text(graphics, box(left + padding, y, span - padding - 4, row_height), texts[column], p->text, 13, 0);
        }
        paint_fill(graphics, box(row.left, row.bottom - 1, rows_width, 1), p->border);
    }
    if (!page->following.work_count) {
        paint_text(graphics, box(rows.left, rows.top + 23, rows_width, 44), L"还没有追更作品", p->muted, 14, TEXT_CENTER);
    }
    paint_unclip(graphics);
    page->vertical_track = box(board.right - 9, rows.top + 4, 8, height_of(rows) - 8);
    scroll_bar(page, graphics, page->vertical_track, ACTION_SCROLL_Y, page->scroll_y, page->max_y);
}

static size_t text_lines(const wchar_t *text, size_t characters, size_t maximum)
{
    if (!text || !*text) return 0;
    size_t lines = (wcslen(text) + characters - 1) / characters;
    return lines < maximum ? lines : maximum;
}

static void link_label(const PlaybackLink *link, wchar_t *text, size_t capacity)
{
    swprintf(text, capacity, L"%ls%.160ls", link->preferred ? L"★ " : L"", link->name);
}

static void work_detail(FollowingPage *page, Graphics *graphics)
{
    const Palette *p = &palettes[page->theme];
    const FollowedWork *work = page_selected_work(page);
    Rect panel = page->detail;
    paint_rounded(graphics, panel, 12, p->surface, p->border, 1);
    size_t summary_lines = work ? text_lines(work->summary, 16, 5) : 0;
    size_t title_lines = work ? text_lines(work->title, 15, 2) : 1;
    bool can_resume = work && work->resume_url;
    float watch_height = can_resume && work->watched_episode > 0 ? 39 : 22;
    float content_height = 349 + 18 * (float)summary_lines + 21 * (float)title_lines + watch_height +
                           (can_resume ? 44 : 0) + (work ? 44 : 0);
    page->max_detail = fmaxf(0, content_height - height_of(panel));
    page->detail_scroll = clamp_offset(page->detail_scroll, page->max_detail);
    Rect clip = box(panel.left + 2, panel.top + 7, width_of(panel) - 4, height_of(panel) - 14);
    paint_clip(graphics, clip);
    float x = panel.left + 12;
    float width = width_of(panel) - 24;
    float y = panel.top + 12 - page->detail_scroll;
    cover(graphics, p, box(x, y, width, 150), work);
    y += 157;
    paint_text(graphics, box(x, y, width, 21 * (float)title_lines), work ? work->title : L"选择一部作品", p->text, 14,
               TEXT_BOLD | TEXT_TOP | TEXT_WRAP);
    y += 24 + 21 * (float)(title_lines - 1);
    wchar_t schedule[100];
    if (page->airing < page->following.airing_count) {
        const Airing *entry = &page->following.airings[page->airing];
        SYSTEMTIME date = calendar_parts(entry->day);
        wchar_t episode[32];
        episode_label(entry, episode);
        if (entry->pending) wcscpy(schedule, L"时间待定 · Bangumi 星期参考\n不代表本周一定更新");
        else swprintf(schedule, ARRAYSIZE(schedule), L"%02u月%02u日 %ls · %ls\n%ls", (unsigned)date.wMonth, (unsigned)date.wDay,
                      entry->time, episode, entry->aired ? L"计划时间已到" : L"预计更新");
    } else if (work && work->next_time[0]) {
        swprintf(schedule, ARRAYSIZE(schedule), L"下一集 · %ls", work->next_time);
    } else {
        wcscpy(schedule, work ? L"暂无后续日程" : L"点击日历卡片，或从“全部追更”中选择作品。" );
    }
    paint_text(graphics, box(x, y, width, 37), schedule, p->muted, 13, TEXT_TOP | TEXT_WRAP);
    y += 43;
    button(page, graphics, box(x, y, width, 38), clip, L"内置播放", work ? ACTION_PLAY : ACTION_NONE, 0, work != NULL, false);
    y += 44;
    if (summary_lines) {
        paint_text(graphics, box(x, y, width, 18 * (float)summary_lines), work->summary, p->muted, 13, TEXT_TOP | TEXT_WRAP);
        y += 18 * (float)summary_lines;
    }
    y += 14;
    paint_text(graphics, box(x, y, width - 62, 22), L"播放地址", p->text, 13, 0);
    if (work) button(page, graphics, box(x + width - 54, y - 2, 54, 24), clip, L"管理", ACTION_MANAGE_FOLLOW_LINKS, 0, false, false);
    bool has_link = work && page->link < work->link_count;
    wchar_t label[170];
    if (has_link) link_label(&work->links[page->link], label, ARRAYSIZE(label));
    else wcscpy(label, work ? L"播放时从 AGE 查找片源" : L"尚未添加播放地址");
    Rect field = box(x, y + 24, width, 37);
    page->link_field = field;
    int hit = add_hit(page, intersection(field, clip), has_link ? ACTION_LINK_MENU : ACTION_NONE, 0);
    bool focused = hit >= 0 && page->focus == hit;
    bool active = hit >= 0 && (focused || page->link_menu ||
                  contains(intersection(field, clip), page->mouse_x, page->mouse_y));
    paint_rounded(graphics, field, 7, p->surface, active ? p->primary : p->border, focused ? 2 : 1);
    paint_text(graphics, box(x + 9, y + 24, width - 32, 37), label, has_link ? p->text : p->muted, 13, 0);
    if (has_link) paint_chevron(graphics, box(field.right - 28, field.top, 20, height_of(field)),
                                page->link_menu ? CHEVRON_UP : CHEVRON_DOWN, 10, active ? p->primary : p->text);
    wchar_t watch[140] = L"尚无观看记录";
    if (can_resume) {
        wchar_t position[30];
        if (work->completed) wcscpy(position, L"已看完");
        else swprintf(position, ARRAYSIZE(position), L"看到 %02d:%02d", work->position_seconds / 60, work->position_seconds % 60);
        if (work->watched_episode > 0) {
            swprintf(watch, ARRAYSIZE(watch), L"上次观看第 %d 集 · %ls\n已看至第 %d 集",
                     work->resume_episode, position, work->watched_episode);
        } else {
            swprintf(watch, ARRAYSIZE(watch), L"上次观看第 %d 集 · %ls", work->resume_episode, position);
        }
    }
    paint_text(graphics, box(x, y + 67, width, watch_height), watch, p->muted, 13, TEXT_TOP | TEXT_WRAP);
    if (can_resume) {
        button(page, graphics, box(x, y + 72 + watch_height, width, 36), clip, L"打开上次观看地址",
               ACTION_RESUME, 0, false, false);
    }
    if (work) {
        float archive_y = y + 75 + watch_height + (can_resume ? 42 : 0);
        float half = (width - 8) / 2;
        button(page, graphics, box(x, archive_y, half, 36), clip, L"看完并归档",
               ACTION_ARCHIVE_FOLLOWING, 0, false, false);
        button(page, graphics, box(x + half + 8, archive_y, half, 36), clip, L"取消追更",
               ACTION_UNFOLLOW_WORK, 0, false, false);
    }
    paint_unclip(graphics);
    page->detail_track = box(panel.right + 4, panel.top + 1, 8, height_of(panel) - 2);
    scroll_bar(page, graphics, page->detail_track, ACTION_SCROLL_DETAIL, page->detail_scroll, page->max_detail);
}

static void link_choices(FollowingPage *page, Graphics *graphics)
{
    const FollowedWork *work = page_selected_work(page);
    if (!page->link_menu || !page->detail_visible || !work || !work->link_count ||
        height_of(intersection(page->link_field, page->detail)) < 10) return;
    const Palette *p = &palettes[page->theme];
    const float row_height = 32;
    Rect field = page->link_field;
    float below = page->height - footer_height - field.bottom - 8;
    float above = field.top - 8;
    bool opens_down = below >= 3 * row_height || below >= above;
    size_t fit = (size_t)fmaxf(1, floorf(((opens_down ? below : above) - 8) / row_height));
    page->link_rows = fit < work->link_count ? fit : work->link_count;
    if (page->link_offset > work->link_count - page->link_rows) page->link_offset = work->link_count - page->link_rows;
    float height = 8 + (float)page->link_rows * row_height;
    Rect popup = box(field.left, opens_down ? field.bottom + 3 : field.top - height - 3, width_of(field), height);
    paint_rounded(graphics, popup, 8, p->surface, p->primary, 1);
    for (size_t row = 0; row < page->link_rows; ++row) {
        size_t index = page->link_offset + row;
        Rect area = box(popup.left + 5, popup.top + 4 + (float)row * row_height, width_of(popup) - 10, row_height);
        int hit = add_hit(page, area, ACTION_LINK_OPTION, index);
        if (page->link == index || (hit >= 0 && page->focus == hit) || contains(area, page->mouse_x, page->mouse_y)) {
            paint_rounded(graphics, area, 5, p->soft, p->soft, 0);
        }
        wchar_t text[170];
        link_label(&work->links[index], text, ARRAYSIZE(text));
        paint_text(graphics, box(area.left + 6, area.top, width_of(area) - 12, row_height), text, p->text, 13, 0);
    }
}

static void settings_page(FollowingPage *page, Graphics *graphics, Rect view)
{
    const Palette *p = &palettes[page->theme];
    float x = view.left;
    float width = fminf(width_of(view), 1060);
    page_header(graphics, p, x, L"设置", L"主题外观、悬浮窗与本地数据");
    button(page, graphics, box(x + width - 142, 27, 142, 36), view,
           page->reminder_enabled ? L"桌面悬浮窗 · 已开启" : L"桌面悬浮窗 · 已关闭",
           ACTION_TOGGLE_REMINDER, 0, false, page->reminder_enabled);
    button(page, graphics, box(x + width - 259, 27, 109, 36), view, L"悬浮窗外观",
           ACTION_REMINDER_APPEARANCE, 0, false, false);
    Rect card = box(x, 85, width, 273);
    paint_rounded(graphics, card, 12, p->surface, p->border, 1);
    paint_text(graphics, box(x + 16, 94, width - 32, 30), L"主题风格", p->text, 18, TEXT_BOLD);
    float tile_width = (width - 56) / 3;
    for (size_t index = 0; index < THEME_COUNT; ++index) {
        float left = x + 16 + (tile_width + 12) * (float)index;
        Rect tile = box(left, 133, tile_width, 164);
        const Palette *preview = &palettes[index];
        int hit = add_hit(page, tile, ACTION_THEME, index);
        bool selected = (Theme)index == page->theme;
        bool highlight = selected || (hit >= 0 && page->focus == hit) || contains(tile, page->mouse_x, page->mouse_y);
        paint_rounded(graphics, tile, 9, selected ? p->soft : p->surface, highlight ? p->primary : p->border, selected ? 2 : 1);
        Rect scene = box(left + 10, 143, tile_width - 20, 86);
        paint_rounded(graphics, scene, 7, preview->base, preview->border, 0);
        float picture_width = fminf(72, width_of(scene) / 3);
        paint_picture(graphics, box(scene.left, scene.top, picture_width, height_of(scene)), NULL, 110 + (unsigned)index, 6, .6f);
        float sample_x = scene.left + picture_width + 10;
        float available = scene.right - sample_x - 10;
        paint_rounded(graphics, box(sample_x, 154, available, 18), 4, preview->primary, preview->primary, 0);
        paint_rounded(graphics, box(sample_x, 181, available, 37), 5, preview->surface, preview->border, 1);
        paint_text(graphics, box(left + 12, 232, tile_width - 24, 25), preview->name, p->text, 16, TEXT_BOLD);
        paint_text(graphics, box(left + 12, 258, tile_width - 24, 33), preview->description, p->muted, 12, TEXT_TOP | TEXT_WRAP);
    }
    button(page, graphics, box(card.right - 110, 309, 94, 36), card, L"应用外观", ACTION_APPLY_THEME, 0, true, false);
    button(page, graphics, box(card.right - 212, 309, 94, 36), card, L"撤销预览", ACTION_REVERT_THEME, 0, false, false);
    button(page, graphics, box(card.left + 16, 309, 94, 36), card, L"恢复默认", ACTION_RESET_THEME, 0, false, false);

    Rect directory = box(x, 370, width, 75);
    paint_rounded(graphics, directory, 12, p->surface, p->border, 1);
    paint_text(graphics, box(x + 16, 379, width - 265, 27), L"数据保存位置", p->text, 18, TEXT_BOLD);
    const wchar_t *path = graphics->data_directory;
#ifdef ANIDESK_INSTALLED
    if (!path) path = L"E:\\AniDesk\\Data";
    button(page, graphics, box(directory.right - 116, 390, 100, 36), directory, L"迁移数据",
           !page->sample && !page->busy ? ACTION_DATA_MOVE : ACTION_NONE, 0, false, false);
#else
    if (!path) path = L"便携版目录\\data-c";
#endif
    paint_text(graphics, box(x + 16, 408, width - 255, 24), path, p->muted, 13, 0);
    button(page, graphics, box(directory.right - 224, 390, 100, 36), directory, L"打开目录",
           page->sample ? ACTION_NONE : ACTION_DATA_OPEN, 0, false, false);
    Rect backup = box(x, 457, width, 96);
    paint_rounded(graphics, backup, 12, p->surface, p->border, 1);
    paint_text(graphics, box(x + 16, 466, 87, 27), L"本地备份", p->text, 18, TEXT_BOLD);
    paint_text(graphics, box(x + 110, 468, width - 126, 24), L"导入旧版 .anibackup，或按类别导出本机记录。", p->muted, 13, 0);
    bool active = !page->sample && !page->busy;
    button(page, graphics, box(x + 16, 504, 102, 36), backup, L"导入备份",
           active ? ACTION_BACKUP_IMPORT : ACTION_NONE, 0, active, false);
    button(page, graphics, box(x + 130, 504, 102, 36), backup, L"导出追更",
           active ? ACTION_BACKUP_EXPORT : ACTION_NONE, 0, false, false);
    button(page, graphics, box(x + 244, 504, 102, 36), backup, L"导出补番",
           active ? ACTION_BACKUP_EXPORT : ACTION_NONE, 1, false, false);
    button(page, graphics, box(x + 358, 504, 102, 36), backup, L"导出仓库",
           active ? ACTION_BACKUP_EXPORT : ACTION_NONE, 2, false, false);
}

void page_render(FollowingPage *page, Graphics *graphics, float width, float height)
{
    const Palette *p = &palettes[page->theme];
    page->width = width;
    page->height = height;
    page->hit_count = 0;
    Rect view = box(sidebar_width + 28, 0, fmaxf(1, width - sidebar_width - 56), height - footer_height);
    paint_gradient(graphics, box(0, 0, width, height), p->base, p->gradient_end, false, 1);
    paint_ellipse(graphics, box(width - 255, -100, 380, 380), p->secondary, .11f);
    paint_ellipse(graphics, box(150, height - 150, 290, 290), p->secondary, .1f);
    sidebar(page, graphics, height);
    const wchar_t *status = page->sample ? L"功能展示 · 示例作品与观看记录" : L"准备就绪";
    if (page->notice) status = page->notice;
    if (page->status == SCHEDULE_MISSING) status = L"可在本季番剧中开始追更，或在设置中导入备份";
    if (page->status == SCHEDULE_UNREADABLE) status = L"数据库副本无法读取，请重新复制后刷新";
    paint_fill(graphics, box(0, height - footer_height, width, footer_height), p->sidebar);
    paint_fill(graphics, box(0, height - footer_height, width, 1), p->border);
    paint_text(graphics, box(6, height - footer_height, width - 12, footer_height), status, p->muted, 12, 0);

    memset(page->library.fields, 0, sizeof page->library.fields);
    if (page->section == PAGE_SETTINGS) {
        settings_page(page, graphics, view);
        return;
    }
    LibraryKind kind;
    if (page_library_kind(page->section, &kind)) {
        library_view_render(page, graphics, view, kind);
        return;
    }

    float x = view.left;
    page->detail_visible = page->detail_preference < 0 ? width - sidebar_width - 40 >= 1120 : page->detail_preference != 0;
    page_header(graphics, p, x, L"这周，追点什么？", L"我的追更 · 按本机时区显示已获取的日程");
    wchar_t label[48];
    swprintf(label, ARRAYSIZE(label), L"全部追更 · %zu", page->following.work_count);
    button(page, graphics, box(x, 90, 82, 37), view, L"每周放送", ACTION_CALENDAR, 0, false, !page->show_list);
    button(page, graphics, box(x + 88, 90, 106, 37), view, label, ACTION_LIST, 0, false, page->show_list);
    button(page, graphics, box(view.right - 259, 90, 81, 37), view, L"悬浮窗",
           page->reminder_enabled ? ACTION_SHOW_REMINDER : ACTION_NONE, 0, false, false);
    button(page, graphics, box(view.right - 171, 90, 82, 37), view, L"作品详情", ACTION_DETAIL, 0, false, page->detail_visible);
    button(page, graphics, box(view.right - 82, 90, 82, 37), view,
           page->busy ? L"处理中…" : page->sample ? L"刷新日程" : L"同步日程",
           page->busy ? ACTION_NONE : ACTION_REFRESH, 0, !page->busy, false);

    SYSTEMTIME first = calendar_parts(page->monday);
    SYSTEMTIME last = calendar_parts(page->monday + 6);
    swprintf(label, ARRAYSIZE(label), L"%04u.%02u.%02u — %02u.%02u", (unsigned)first.wYear, (unsigned)first.wMonth,
             (unsigned)first.wDay, (unsigned)last.wMonth, (unsigned)last.wDay);
    button(page, graphics, box(x, 134, 38, 37), view, NULL, ACTION_PREVIOUS, 0, false, false);
    paint_text(graphics, box(x + 44, 134, 148, 37), label, p->text, 14, TEXT_BOLD);
    button(page, graphics, box(x + 194, 134, 38, 37), view, NULL, ACTION_NEXT, 0, false, false);
    button(page, graphics, box(x + 238, 134, 54, 37), view, L"本周", ACTION_CURRENT, 0, false, false);

    size_t pending = 0;
    for (size_t index = 0; index < page->following.airing_count; ++index) pending += page->following.airings[index].pending;
    wchar_t note[150];
    swprintf(note, ARRAYSIZE(note), L"本周 %zu 条日程 · %zu 部时间待定 · 预计日程和星期参考仅供参考。",
             page->following.airing_count - pending, pending);
    paint_text(graphics, box(x, 175, width_of(view), 22), note, p->muted, 13, 0);

    float height_body = fmaxf(75, height - 252);
    float detail_width = 248;
    page->board = box(x, 202, width_of(view) - (page->detail_visible ? detail_width + 26 : 0), height_body);
    page->detail = box(view.right - detail_width - 13, 202, detail_width, height_body);
    if (page->show_list) work_list(page, graphics);
    else week_board(page, graphics);
    if (page->detail_visible) work_detail(page, graphics);
    link_choices(page, graphics);
}

PageHit page_hit_at(const FollowingPage *page, float x, float y)
{
    for (size_t index = page->hit_count; index > 0; --index) {
        PageHit hit = page->hits[index - 1];
        if (page->link_menu && hit.action != ACTION_LINK_OPTION && hit.action != ACTION_LINK_MENU) continue;
        if (contains(hit.area, x, y)) return hit;
    }
    return (PageHit){0};
}

void page_scroll(FollowingPage *page, float x, float y, float amount, bool horizontal)
{
    if (page->section == PAGE_SETTINGS) return;
    LibraryKind kind;
    if (page_library_kind(page->section, &kind)) {
        LibraryPane *pane = &page->library.panes[kind];
        if (contains(page->detail, x, y)) pane->detail_scroll = clamp_offset(pane->detail_scroll + amount, page->max_detail);
        else if (contains(page->board, x, y)) pane->scroll = clamp_offset(pane->scroll + amount, page->max_y);
        page->focus = -1;
        return;
    }
    if (page->link_menu) {
        const FollowedWork *work = page_selected_work(page);
        if (work && page->link_rows < work->link_count) {
            float position = (float)page->link_offset + amount / 38;
            page->link_offset = (size_t)clamp_offset(position, (float)(work->link_count - page->link_rows));
        }
        return;
    }
    if (page->detail_visible && contains(page->detail, x, y)) {
        page->detail_scroll = clamp_offset(page->detail_scroll + amount, page->max_detail);
    } else if (contains(page->board, x, y)) {
        if (horizontal || (page->max_y == 0 && page->max_x > 0)) {
            page->scroll_x = clamp_offset(page->scroll_x + amount, page->max_x);
        } else {
            page->scroll_y = clamp_offset(page->scroll_y + amount, page->max_y);
        }
    }
    page->focus = -1;
}

void page_scroll_track(FollowingPage *page, PageAction action, float x, float y)
{
    float *value = &page->scroll_x;
    float maximum = page->max_x;
    Rect track = page->horizontal_track;
    bool horizontal = action == ACTION_SCROLL_X;
    if (action == ACTION_SCROLL_Y) {
        value = &page->scroll_y;
        maximum = page->max_y;
        track = page->vertical_track;
    } else if (action == ACTION_SCROLL_DETAIL) {
        value = &page->detail_scroll;
        maximum = page->max_detail;
        track = page->detail_track;
    }
    LibraryKind kind;
    if (page_library_kind(page->section, &kind)) {
        LibraryPane *pane = &page->library.panes[kind];
        value = action == ACTION_SCROLL_DETAIL ? &pane->detail_scroll : &pane->scroll;
    }
    if (maximum <= 0) return;
    float span = horizontal ? width_of(track) : height_of(track);
    float thumb_size = fmaxf(24, span * span / (span + maximum));
    float position = (horizontal ? x - track.left : y - track.top) - thumb_size / 2;
    if (span > thumb_size) *value = maximum * clamp_offset(position / (span - thumb_size), 1);
    page->focus = -1;
}

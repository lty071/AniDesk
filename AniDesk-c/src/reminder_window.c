#include "reminder_window.h"
#include "page_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <windowsx.h>

enum { REMINDER_TIMER = 1, SCROLL_TIMER, REPOSITION = WM_APP + 1, PANEL_RADIUS = 16, SCROLL_MS = 165 };
static const wchar_t reminder_class[] = L"AniDesk.C.Reminder";

typedef struct {
    float inset, list_top, row_height, row_gap, group_height, cover_width, cover_height;
} ReminderLayout;

static const ReminderLayout layouts[REMINDER_STYLE_COUNT] = {
    {16, 80, 86, 9, 33, 49, 68},
    {19, 72, 71, 2, 30, 38, 54},
    {16, 87, 100, 9, 32, 61, 82}
};

typedef struct {
    const FollowedWork *work;
    const Airing *airing;
} ReminderCard;

typedef struct {
    Following weeks[2];
    ReminderCard *cards;
    size_t count, count_today;
    Day today;
    ScheduleStatus status;
} ReminderData;

typedef enum { REMINDER_NONE, REMINDER_HIDE, REMINDER_PLAY, REMINDER_MENU, REMINDER_SCROLL } ReminderAction;
typedef struct { ReminderAction action; size_t index; } ReminderHit;

struct ReminderWindow {
    HWND window;
    Graphics graphics;
    const wchar_t *database, *directory, *preferences;
    ReminderOpen open;
    void *context;
    Theme theme;
    ReminderAppearance appearance;
    ReminderData data;
    HMONITOR monitor;
    wchar_t screen[CCHDEVICENAME];
    RECT hot_zone;
    int offset, region_width, region_height, region_diameter;
    bool sample, enabled, left, dirty, moving, menu_open, edge_blocked;
    ULONGLONG refresh_after, hide_after, scroll_since;
    const wchar_t *notice;
    float mouse_x, mouse_y, scroll, scroll_from, scroll_target, thumb_grab;
    bool thumb_drag;
    BOOL animate_scroll;
    UINT wheel_lines;
    ReminderHit pressed;
};

static void free_data(ReminderData *data)
{
    free(data->cards);
    free_following(&data->weeks[0]);
    free_following(&data->weeks[1]);
    *data = (ReminderData){0};
}

static ScheduleStatus read_cards(ReminderData *data, const wchar_t *database, Day today, bool sample)
{
    data->today = today;
    Day monday = calendar_monday(today);
    bool separate = today == monday && !sample;
    ScheduleStatus status;
    if (sample) {
        status = sample_following(monday, today, &data->weeks[0]) ? SCHEDULE_OK : SCHEDULE_UNREADABLE;
        if (status == SCHEDULE_OK) {
            Airing *airings = data->weeks[0].airings;
            for (size_t i = 0; i < data->weeks[0].airing_count; ++i) {
                airings[i].day = today - (i > 1);
                airings[i].aired = i != 1;
            }
        }
    } else {
        status = load_following(database, monday, &data->weeks[0]);
        if (status == SCHEDULE_OK && separate) status = load_following(database, monday - 7, &data->weeks[1]);
    }
    if (status != SCHEDULE_OK) return status;
    size_t capacity = data->weeks[0].airing_count + data->weeks[1].airing_count;
    if (capacity && !(data->cards = calloc(capacity, sizeof *data->cards))) return SCHEDULE_UNREADABLE;
    for (int day = 0; day < 2; ++day) {
        const Following *week = &data->weeks[day && separate ? 1 : 0];
        for (size_t i = 0; i < week->airing_count; ++i) {
            const Airing *item = &week->airings[i];
            if (item->day != today - day || item->pending || item->work >= week->work_count) continue;
            data->cards[data->count++] = (ReminderCard){&week->works[item->work], item};
        }
        if (!day) data->count_today = data->count;
    }
    return SCHEDULE_OK;
}

static void refresh_cards(ReminderWindow *reminder)
{
    ULONGLONG now = GetTickCount64();
    if ((!reminder->dirty && now < reminder->refresh_after) || reminder->pressed.action ||
        reminder->menu_open || reminder->moving || reminder->thumb_drag) return;
    Day today = calendar_today();
    ReminderData next = {0};
    ScheduleStatus status = read_cards(&next, reminder->database, today, reminder->sample);
    if (status == SCHEDULE_OK || reminder->data.today != today) {
        if (reminder->data.today != today) {
            reminder->scroll = reminder->scroll_from = reminder->scroll_target = 0;
            reminder->scroll_since = 0;
            KillTimer(reminder->window, SCROLL_TIMER);
        }
        free_data(&reminder->data);
        if (status != SCHEDULE_OK) free_data(&next);
        reminder->data = next;
        reminder->data.today = today;
    } else free_data(&next);
    reminder->data.status = status;
    reminder->dirty = false;
    reminder->refresh_after = now + 30000;
    InvalidateRect(reminder->window, NULL, FALSE);
}

static Rect list_rect(const ReminderWindow *reminder, float width, float height)
{
    const ReminderLayout *layout = &layouts[reminder->appearance.style];
    return box(layout->inset, layout->list_top, width - 2 * layout->inset, fmaxf(0, height - layout->list_top - 35));
}

static Rect hide_rect(float width) { return box(width - 68, 19, 51, 29); }

static float scroll_limit(const ReminderWindow *reminder, Rect list)
{
    const ReminderData *data = &reminder->data;
    const ReminderLayout *layout = &layouts[reminder->appearance.style];
    int groups = (data->count_today > 0) + (data->count > data->count_today);
    return fmaxf(0, (float)data->count * (layout->row_height + layout->row_gap) + groups * layout->group_height - height_of(list));
}

static Rect card_rect(const ReminderWindow *reminder, Rect list, size_t index)
{
    const ReminderLayout *layout = &layouts[reminder->appearance.style];
    float top = list.top + layout->group_height + (float)index * (layout->row_height + layout->row_gap) - reminder->scroll;
    if (reminder->data.count_today && index >= reminder->data.count_today) top += layout->group_height;
    return box(list.left, top, width_of(list) - 11, layout->row_height);
}

static Rect track_rect(Rect list) { return box(list.right - 9, list.top, 9, height_of(list)); }

static Rect thumb_rect(const ReminderWindow *reminder, Rect list, float limit)
{
    float height = height_of(list);
    float thumb = fminf(height, fmaxf(24, height * height / (height + limit)));
    float top = list.top + (height - thumb) * clamp_offset(reminder->scroll, limit) / limit;
    return box(list.right - 9, top, 9, thumb);
}

static Rect menu_rect(Rect card) { return box(card.right - 40, (card.top + card.bottom - 31) / 2, 30, 31); }

static ReminderHit hit_at(ReminderWindow *reminder, float width, float height, float x, float y)
{
    if (contains(hide_rect(width), x, y)) return (ReminderHit){REMINDER_HIDE, 0};
    Rect list = list_rect(reminder, width, height);
    if (!contains(list, x, y)) return (ReminderHit){0};
    float limit = scroll_limit(reminder, list);
    reminder->scroll = clamp_offset(reminder->scroll, limit);
    if (limit && contains(track_rect(list), x, y)) return (ReminderHit){REMINDER_SCROLL, 0};
    for (size_t i = 0; i < reminder->data.count; ++i) {
        Rect row = card_rect(reminder, list, i);
        if (!contains(row, x, y)) continue;
        size_t links = reminder->data.cards[i].work->link_count;
        if (links > 1 && contains(menu_rect(row), x, y)) return (ReminderHit){REMINDER_MENU, i};
        return (ReminderHit){REMINDER_PLAY, i};
    }
    return (ReminderHit){0};
}

static void paint_group(Graphics *g, const Palette *p, Rect list, float top, Day day, bool today)
{
    wchar_t caption[20];
    SYSTEMTIME date = calendar_parts(day);
    swprintf(caption, ARRAYSIZE(caption), L"%u月%u日", (unsigned)date.wMonth, (unsigned)date.wDay);
    paint_text(g, box(list.left + 1, top, 37, 25), today ? L"今天" : L"昨天", p->text, 14, TEXT_BOLD);
    paint_text(g, box(list.left + 43, top + 1, width_of(list) - 53, 24), caption, p->muted, 12, 0);
}

static void paint_card(ReminderWindow *reminder, Graphics *g, const Palette *p, Rect row, const ReminderCard *card)
{
    const FollowedWork *work = card->work;
    const Airing *item = card->airing;
    const ReminderLayout *layout = &layouts[reminder->appearance.style];
    bool plain = reminder->appearance.style == REMINDER_LIST;
    bool cinema = reminder->appearance.style == REMINDER_CINEMA;
    bool hot = !reminder->scroll_since && contains(row, reminder->mouse_x, reminder->mouse_y);
    bool more = work->link_count > 1;
    if (!plain || hot) paint_rounded(g, row, plain ? 8 : 12, hot ? p->alternate : p->surface, p->surface, 0);
    if (plain) paint_fill(g, box(row.left + 52, row.bottom - 1, width_of(row) - 52, 1), p->base);
    float center = (row.top + row.bottom) / 2;
    float radius = cinema ? 8 : 6;
    Rect cover = box(row.left + (plain ? 1 : 8), center - layout->cover_height / 2, layout->cover_width, layout->cover_height);
    paint_rounded(g, cover, radius, p->soft, p->soft, 0);
    if (!(work->embedded_cover && paint_embedded_picture(g, cover, work->id, radius)))
        paint_picture(g, cover, work->cover_key, work->art, radius, .46f);
    float x = cover.right + 10;
    float right = more ? menu_rect(row).left - 4 : row.right - 10;
    Rect play = box(right - 59, center - 15, 59, 30);
    float text_width = play.left - x - 8;
    paint_text(g, box(x, center - 31, text_width, 26), work->title, p->text, cinema ? 18 : 16, TEXT_BOLD);
    wchar_t detail[52];
    if (item->episode > 0) swprintf(detail, ARRAYSIZE(detail), L"%ls  ·  第 %d 集", item->time, item->episode);
    else swprintf(detail, ARRAYSIZE(detail), L"%ls%ls", item->time, item->manual ? L"  ·  手动时间" : L"");
    paint_text(g, box(x, center - 4, text_width, 19), detail, p->text, 12, 0);
    paint_text(g, box(x, center + 15, text_width, 19), item->estimated ? L"预计 · bangumi-data" : item->aired ? L"计划时间已到" : L"等待放送",
        p->muted, 12, 0);
    unsigned fill = cinema ? p->primary : p->soft;
    unsigned text_color = cinema ? p->primary_text : p->primary;
    if (!plain || hot) paint_rounded(g, play, 15, fill, fill, 0);
    float left = play.left + 10;
    const D2D1_POINT_2F triangle[] = {{left, center - 4}, {left + 6, center}, {left, center + 4}};
    paint_triangle(g, triangle, text_color);
    paint_text(g, box(play.left + 19, play.top, 35, height_of(play)), L"播放", text_color, 12, TEXT_CENTER | TEXT_BOLD);
    if (more) {
        Rect menu = menu_rect(row);
        if (contains(menu, reminder->mouse_x, reminder->mouse_y)) paint_rounded(g, menu, 8, p->soft, p->soft, 0);
        float middle = (menu.left + menu.right) / 2;
        for (int i = -1; i <= 1; ++i) paint_ellipse(g, box(middle + i * 4.5f - 1.35f, center - 1.35f, 2.7f, 2.7f), p->muted, 1);
    }
}

static void paint_board(ReminderWindow *reminder, Graphics *g, float width, float height)
{
    bool plain = reminder->appearance.style == REMINDER_LIST;
    bool cinema = reminder->appearance.style == REMINDER_CINEMA;
    const Palette *p = page_palette(cinema ? THEME_STARLIGHT : reminder->theme);
    const ReminderLayout *layout = &layouts[reminder->appearance.style];
    const ReminderData *data = &reminder->data;
    Rect list = list_rect(reminder, width, height);
    float limit = scroll_limit(reminder, list);
    reminder->scroll = clamp_offset(reminder->scroll, limit);
    unsigned background = plain ? p->surface : p->base;
    if (reminder->window) paint_fill(g, box(0, 0, width, height), background);
    else paint_rounded(g, box(0, 0, width, height), PANEL_RADIUS, background, background, 0);
    paint_text(g, box(layout->inset, cinema ? 16 : 11, width - 92, 38), L"近两日追更", p->text, plain ? 22 : 25, TEXT_BOLD);
    wchar_t count[50];
    swprintf(count, ARRAYSIZE(count), L"今天 %zu 部  ·  昨天 %zu 部", data->count_today, data->count - data->count_today);
    paint_text(g, box(layout->inset + 1, cinema ? 53 : 45, width - 95, 22), count, p->muted, 12, 0);
    Rect hide = hide_rect(width);
    if (!plain || contains(hide, reminder->mouse_x, reminder->mouse_y))
        paint_rounded(g, hide, 14, contains(hide, reminder->mouse_x, reminder->mouse_y) ? p->soft : p->surface, p->surface, 0);
    paint_text(g, hide, L"收起", p->text, 12, TEXT_CENTER);
    if (plain) paint_fill(g, box(layout->inset, layout->list_top - 6, width - 2 * layout->inset, 1), p->border);

    if (!data->count) {
        const wchar_t *heading = data->status == SCHEDULE_UNREADABLE ? L"暂时读不到追更日程" : L"近两日暂无日程";
        const wchar_t *detail = data->status == SCHEDULE_MISSING ? L"先在 C 版载入自己的追更数据" : L"在「我的追更」同步日程后会显示在这里";
        paint_text(g, box(list.left, list.top + 40, width_of(list), 29), heading, p->text, 17, TEXT_CENTER | TEXT_BOLD);
        paint_text(g, box(list.left, list.top + 77, width_of(list), 34), detail, p->muted, 12, TEXT_CENTER);
    } else {
        paint_clip(g, list);
        float top = list.top - reminder->scroll;
        if (data->count_today) paint_group(g, p, list, top, data->today, true);
        if (data->count > data->count_today) {
            float yesterday_top = top + (data->count_today ? layout->group_height +
                (float)data->count_today * (layout->row_height + layout->row_gap) : 0);
            paint_group(g, p, list, yesterday_top, data->today - 1, false);
        }
        for (size_t i = 0; i < data->count; ++i) {
            Rect row = card_rect(reminder, list, i);
            if (row.bottom > list.top && row.top < list.bottom) paint_card(reminder, g, p, row, &data->cards[i]);
        }
        paint_unclip(g);
    }
    if (limit > 0) {
        Rect thumb = thumb_rect(reminder, list, limit);
        bool hot = reminder->thumb_drag || contains(track_rect(list), reminder->mouse_x, reminder->mouse_y);
        float width_thumb = hot ? 5 : 3;
        unsigned color = hot ? p->primary : p->border;
        paint_rounded(g, box(list.right - width_thumb, thumb.top, width_thumb, height_of(thumb)), 3, color, color, 0);
    }
    const wchar_t *footer = reminder->notice ? reminder->notice : data->status != SCHEDULE_OK && data->count ?
        L"正在显示上次读到的日程" : L"拖动标题可换边";
    paint_text(g, box(layout->inset + 1, height - 30, width - 2 * layout->inset, 22), footer, p->muted, 12, 0);
}

static UINT window_dpi(HWND window)
{
    UINT dpi = GetDpiForWindow(window);
    return dpi ? dpi : 96;
}

static void client_size(HWND window, float *width, float *height)
{
    RECT bounds;
    GetClientRect(window, &bounds);
    float factor = 96.f / window_dpi(window);
    *width = bounds.right * factor;
    *height = bounds.bottom * factor;
}

static void round_window(ReminderWindow *reminder)
{
    RECT client;
    GetClientRect(reminder->window, &client);
    int diameter = MulDiv(2 * PANEL_RADIUS, (int)window_dpi(reminder->window), 96);
    if (client.right <= 0 || client.bottom <= 0 || (client.right == reminder->region_width &&
        client.bottom == reminder->region_height && diameter == reminder->region_diameter)) return;
    HRGN region = CreateRoundRectRgn(0, 0, client.right + 1, client.bottom + 1, diameter, diameter);
    if (!region) return;
    // SetWindowRgn takes ownership on success and can send window position messages synchronously.
    reminder->region_width = client.right;
    reminder->region_height = client.bottom;
    reminder->region_diameter = diameter;
    if (!SetWindowRgn(reminder->window, region, TRUE)) {
        DeleteObject(region);
        reminder->region_diameter = 0;
    }
}

static void read_scroll_options(ReminderWindow *reminder)
{
    reminder->animate_scroll = TRUE;
    reminder->wheel_lines = 3;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &reminder->animate_scroll, 0);
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &reminder->wheel_lines, 0);
}

static void stop_scroll(ReminderWindow *reminder)
{
    if (reminder->scroll_since) KillTimer(reminder->window, SCROLL_TIMER);
    reminder->scroll_since = 0;
    reminder->scroll_target = reminder->scroll;
}

static void step_scroll(ReminderWindow *reminder, ULONGLONG now)
{
    if (!reminder->scroll_since) return;
    float width, height;
    client_size(reminder->window, &width, &height);
    float limit = scroll_limit(reminder, list_rect(reminder, width, height));
    float fraction = fminf(1, (float)(now - reminder->scroll_since) / SCROLL_MS);
    float left = 1 - fraction;
    float progress = 1 - left * left * left;
    reminder->scroll = clamp_offset(reminder->scroll_from + (reminder->scroll_target - reminder->scroll_from) * progress, limit);
    if (fraction >= 1) stop_scroll(reminder);
    InvalidateRect(reminder->window, NULL, FALSE);
}

static void scroll_to(ReminderWindow *reminder, float position, float limit)
{
    float target = clamp_offset(position, limit);
    if (reminder->scroll_since && reminder->scroll_target == target) return;
    if (fabsf(target - reminder->scroll) < .25f || !reminder->animate_scroll ||
        (!reminder->scroll_since && !SetTimer(reminder->window, SCROLL_TIMER, 16, NULL))) {
        reminder->scroll = target;
        stop_scroll(reminder);
        InvalidateRect(reminder->window, NULL, FALSE);
        return;
    }
    reminder->scroll_from = reminder->scroll;
    reminder->scroll_target = target;
    reminder->scroll_since = GetTickCount64();
}

static void scroll_wheel(ReminderWindow *reminder, Rect list, short delta)
{
    float notch = reminder->wheel_lines == WHEEL_PAGESCROLL ? height_of(list) * .85f : (float)reminder->wheel_lines * 22;
    float distance = -delta * notch / WHEEL_DELTA;
    if (!distance) return;
    float base = reminder->scroll_since && (reminder->scroll_target - reminder->scroll) * distance > 0 ?
        reminder->scroll_target : reminder->scroll;
    scroll_to(reminder, base + distance, scroll_limit(reminder, list));
}

static void begin_scrollbar(ReminderWindow *reminder, Rect list)
{
    float limit = scroll_limit(reminder, list);
    if (limit <= 0) return;
    Rect thumb = thumb_rect(reminder, list, limit);
    if (contains(thumb, reminder->mouse_x, reminder->mouse_y)) {
        reminder->thumb_grab = reminder->mouse_y - thumb.top;
        reminder->thumb_drag = true;
        SetCapture(reminder->window);
    } else {
        float distance = height_of(list) * (reminder->mouse_y < thumb.top ? -.85f : .85f);
        scroll_to(reminder, reminder->scroll + distance, limit);
    }
}

static void drag_scrollbar(ReminderWindow *reminder, Rect list)
{
    float limit = scroll_limit(reminder, list);
    if (limit <= 0) return;
    float range = height_of(list) - height_of(thumb_rect(reminder, list, limit));
    if (range <= 0) return;
    reminder->scroll = clamp_offset((reminder->mouse_y - list.top - reminder->thumb_grab) * limit / range, limit);
    reminder->scroll_target = reminder->scroll;
}

static void end_scrollbar(ReminderWindow *reminder)
{
    reminder->thumb_drag = false;
    if (GetCapture() == reminder->window) ReleaseCapture();
}

typedef struct { const wchar_t *device; HMONITOR found; } MonitorSearch;

static BOOL CALLBACK find_monitor(HMONITOR monitor, HDC dc, LPRECT area, LPARAM context)
{
    (void)dc;
    (void)area;
    MonitorSearch *search = (MonitorSearch *)context;
    MONITORINFOEXW info = {.cbSize = sizeof info};
    if (GetMonitorInfoW(monitor, (MONITORINFO *)&info) && _wcsicmp(info.szDevice, search->device) == 0) {
        search->found = monitor;
        return FALSE;
    }
    return TRUE;
}

typedef struct { HMONITOR current; RECT outside; bool exposed; } EdgeSearch;

static BOOL CALLBACK find_neighbour(HMONITOR monitor, HDC dc, LPRECT area, LPARAM context)
{
    (void)dc;
    EdgeSearch *search = (EdgeSearch *)context;
    RECT overlap;
    if (monitor != search->current && IntersectRect(&overlap, &search->outside, area)) {
        search->exposed = false;
        return FALSE;
    }
    return TRUE;
}

static bool edge_exposed(HMONITOR monitor, RECT work, int top, int height, bool left)
{
    int edge = left ? work.left : work.right;
    EdgeSearch search = {monitor, {edge - left, top, edge + !left, top + height}, true};
    EnumDisplayMonitors(NULL, NULL, find_neighbour, (LPARAM)&search);
    return search.exposed;
}

static void place_window(ReminderWindow *reminder, bool reveal)
{
    MONITORINFOEXW info = {.cbSize = sizeof info};
    if (!reminder->monitor || !GetMonitorInfoW(reminder->monitor, (MONITORINFO *)&info)) {
        MonitorSearch search = {reminder->screen, NULL};
        if (*reminder->screen) EnumDisplayMonitors(NULL, NULL, find_monitor, (LPARAM)&search);
        reminder->monitor = search.found ? search.found : MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
        if (!GetMonitorInfoW(reminder->monitor, (MONITORINFO *)&info)) return;
    }
    RECT work = info.rcWork;
    int dpi = (int)window_dpi(reminder->window);
    int width = min(MulDiv(reminder->appearance.width, dpi, 96), work.right - work.left);
    int height = min(MulDiv(reminder->appearance.height, dpi, 96), work.bottom - work.top);
    int y = work.top + min(max(0, MulDiv(reminder->offset, dpi, 96)), work.bottom - work.top - height);
    if (!edge_exposed(reminder->monitor, work, y, height, reminder->left) &&
        edge_exposed(reminder->monitor, work, y, height, !reminder->left)) reminder->left = !reminder->left;
    int x = reminder->left ? work.left : work.right - width;
    int thickness = MulDiv(5, dpi, 96);
    int edge = reminder->left ? work.left : work.right - thickness;
    reminder->hot_zone = (RECT){edge, y, edge + thickness, y + height};
    SetWindowPos(reminder->window, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | (reveal ? SWP_SHOWWINDOW : 0));
    round_window(reminder);
}

static void save_dock(ReminderWindow *reminder)
{
    RECT bounds;
    GetWindowRect(reminder->window, &bounds);
    reminder->monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW info = {.cbSize = sizeof info};
    if (!GetMonitorInfoW(reminder->monitor, (MONITORINFO *)&info)) return;
    wcscpy(reminder->screen, info.szDevice);
    reminder->left = abs(bounds.left - info.rcWork.left) <= abs(bounds.right - info.rcWork.right);
    reminder->offset = MulDiv(max(0, bounds.top - info.rcWork.top), 96, (int)window_dpi(reminder->window));
    place_window(reminder, false);
    if (!reminder->sample && (CreateDirectoryW(reminder->directory, NULL) || GetLastError() == ERROR_ALREADY_EXISTS)) {
        wchar_t offset[20];
        swprintf(offset, ARRAYSIZE(offset), L"%d", reminder->offset);
        WritePrivateProfileStringW(L"overlay", L"screen", reminder->screen, reminder->preferences);
        WritePrivateProfileStringW(L"overlay", L"side", reminder->left ? L"left" : L"right", reminder->preferences);
        WritePrivateProfileStringW(L"overlay", L"y", offset, reminder->preferences);
    }
}

static void hide_window(ReminderWindow *reminder)
{
    reminder->edge_blocked = true;
    stop_scroll(reminder);
    if (reminder->thumb_drag) end_scrollbar(reminder);
    reminder->notice = NULL;
    reminder->pressed = (ReminderHit){0};
    ShowWindow(reminder->window, SW_HIDE);
}

static bool foreground_fullscreen(ReminderWindow *reminder)
{
    HWND active = GetForegroundWindow();
    if (!active || active == reminder->window || (GetWindowLongPtrW(active, GWL_STYLE) & WS_CAPTION)) return false;
    MONITORINFO monitor = {.cbSize = sizeof monitor};
    RECT bounds;
    return GetMonitorInfoW(reminder->monitor, &monitor) && GetWindowRect(active, &bounds) && EqualRect(&bounds, &monitor.rcMonitor);
}

static void track_pointer(ReminderWindow *reminder)
{
    if (!reminder->enabled || reminder->moving || reminder->menu_open) return;
    if (reminder->thumb_drag) {
        if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) end_scrollbar(reminder);
        else {
            reminder->hide_after = GetTickCount64() + 500;
            return;
        }
    }
    POINT cursor;
    if (!GetCursorPos(&cursor)) return;
    bool at_edge = PtInRect(&reminder->hot_zone, cursor);
    if (!at_edge) reminder->edge_blocked = false;
    if (IsWindowVisible(reminder->window)) {
        RECT bounds;
        GetWindowRect(reminder->window, &bounds);
        ULONGLONG now = GetTickCount64();
        if (foreground_fullscreen(reminder)) hide_window(reminder);
        else if (PtInRect(&bounds, cursor)) reminder->hide_after = now + 500;
        else if (now >= reminder->hide_after) hide_window(reminder);
        if (IsWindowVisible(reminder->window)) refresh_cards(reminder);
    } else if (!reminder->sample && at_edge && !reminder->edge_blocked && !foreground_fullscreen(reminder)) {
        reminder_window_show(reminder);
        reminder->hide_after = GetTickCount64() + 500;
    }
}

static void invoke_link(ReminderWindow *reminder, const FollowedWork *work, size_t link, int episode, bool selected_link)
{
    if (reminder->sample) reminder->notice = L"样板中的播放按钮用于演示";
    else if (reminder->open) {
        const wchar_t *url = link < work->link_count ? work->links[link].url : NULL;
        reminder->open(reminder->context, work, url, episode, selected_link);
    }
    InvalidateRect(reminder->window, NULL, FALSE);
}

static void choose_link(ReminderWindow *reminder, const FollowedWork *work, POINT anchor, int episode)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (size_t i = 0; i < work->link_count; ++i) {
        wchar_t label[160];
        swprintf(label, ARRAYSIZE(label), L"%ls%.146ls", work->links[i].preferred ? L"默认 · " : L"", work->links[i].name);
        AppendMenuW(menu, MF_STRING, (UINT_PTR)(i + 1), label);
    }
    reminder->menu_open = true;
    SetForegroundWindow(reminder->window);
    UINT selected = TrackPopupMenu(menu, TPM_NONOTIFY | TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_RIGHTBUTTON, anchor.x, anchor.y, 0, reminder->window, NULL);
    PostMessageW(reminder->window, WM_NULL, 0, 0);
    DestroyMenu(menu);
    reminder->menu_open = false;
    reminder->hide_after = GetTickCount64() + 600;
    if (reminder->enabled && selected) invoke_link(reminder, work, selected - 1, episode, true);
}

static LRESULT CALLBACK reminder_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        ReminderWindow *reminder = ((const CREATESTRUCTW *)lparam)->lpCreateParams;
        reminder->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)reminder);
    }
    ReminderWindow *reminder = (ReminderWindow *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!reminder) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        RECT bounds;
        GetClientRect(window, &bounds);
        UINT dpi = window_dpi(window);
        if (graphics_window(&reminder->graphics, window, (UINT)bounds.right, (UINT)bounds.bottom, dpi)) {
            graphics_begin(&reminder->graphics);
            paint_board(reminder, &reminder->graphics, bounds.right * 96.f / dpi, bounds.bottom * 96.f / dpi);
            if (!graphics_end(&reminder->graphics)) InvalidateRect(window, NULL, FALSE);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_SIZE: round_window(reminder); InvalidateRect(window, NULL, FALSE); return 0;
    case WM_TIMER:
        if (wparam == REMINDER_TIMER) track_pointer(reminder);
        else if (wparam == SCROLL_TIMER) step_scroll(reminder, GetTickCount64());
        return 0;
    case WM_CLOSE: hide_window(reminder); return 0;
    case WM_TIMECHANGE: reminder->dirty = true; return 0;
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
        if (message == WM_SETTINGCHANGE) {
            read_scroll_options(reminder);
            if (!reminder->animate_scroll) stop_scroll(reminder);
        }
        reminder->monitor = NULL;
        PostMessageW(window, REPOSITION, 0, 0);
        return 0;
    case REPOSITION: if (!reminder->moving) place_window(reminder, false); return 0;
    case WM_DPICHANGED: {
        if (reminder->moving) {
            const RECT *next = (const RECT *)lparam;
            SetWindowPos(window, NULL, next->left, next->top, next->right - next->left, next->bottom - next->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        } else PostMessageW(window, REPOSITION, 0, 0);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(window, &point);
        float width, height;
        client_size(window, &width, &height);
        float scale = 96.f / window_dpi(window);
        float x = point.x * scale, y = point.y * scale;
        return y >= 0 && y < layouts[reminder->appearance.style].list_top - 5 && !contains(hide_rect(width), x, y) ? HTCAPTION : HTCLIENT;
    }
    case WM_NCLBUTTONDOWN:
        if (wparam == HTCAPTION) SetForegroundWindow(window);
        break;
    case WM_ENTERSIZEMOVE: stop_scroll(reminder); reminder->moving = true; return 0;
    case WM_EXITSIZEMOVE:
        reminder->moving = false;
        save_dock(reminder);
        reminder->hide_after = GetTickCount64() + 1200;
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: {
        float width, height;
        client_size(window, &width, &height);
        float scale = 96.f / window_dpi(window);
        reminder->mouse_x = GET_X_LPARAM(lparam) * scale;
        reminder->mouse_y = GET_Y_LPARAM(lparam) * scale;
        if (reminder->thumb_drag) {
            if (message == WM_LBUTTONUP) end_scrollbar(reminder);
            else if (message == WM_MOUSEMOVE) drag_scrollbar(reminder, list_rect(reminder, width, height));
            InvalidateRect(window, NULL, FALSE);
            return 0;
        }
        ReminderHit hit = hit_at(reminder, width, height, reminder->mouse_x, reminder->mouse_y);
        if (message == WM_MOUSEMOVE) {
            TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, window, 0};
            TrackMouseEvent(&track);
            SetCursor(LoadCursorW(NULL, hit.action ? IDC_HAND : IDC_ARROW));
        } else if (message == WM_LBUTTONDOWN) {
            stop_scroll(reminder);
            if (hit.action == REMINDER_SCROLL) begin_scrollbar(reminder, list_rect(reminder, width, height));
            else reminder->pressed = hit;
        } else {
            ReminderHit pressed = reminder->pressed;
            reminder->pressed = (ReminderHit){0};
            if (hit.action && pressed.action == hit.action && pressed.index == hit.index) {
                if (hit.action == REMINDER_HIDE) hide_window(reminder);
                else if (hit.index < reminder->data.count) {
                    const ReminderCard *card = &reminder->data.cards[hit.index];
                    if (hit.action == REMINDER_PLAY) invoke_link(reminder, card->work, 0, card->airing->episode, false);
                    else {
                        POINT anchor = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
                        ClientToScreen(window, &anchor);
                        choose_link(reminder, card->work, anchor, card->airing->episode);
                    }
                }
            }
        }
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        reminder->mouse_x = reminder->mouse_y = -1;
        reminder->pressed = (ReminderHit){0};
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        float width, height;
        client_size(window, &width, &height);
        if (!reminder->thumb_drag) scroll_wheel(reminder, list_rect(reminder, width, height), GET_WHEEL_DELTA_WPARAM(wparam));
        return 0;
    }
    case WM_CAPTURECHANGED: reminder->thumb_drag = false; InvalidateRect(window, NULL, FALSE); return 0;
    case WM_KEYDOWN: if (wparam == VK_ESCAPE) { hide_window(reminder); return 0; } break;
    case WM_NCDESTROY:
        reminder->window = NULL;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

ReminderWindow *reminder_window_create(const wchar_t *database, const wchar_t *directory, const wchar_t *preferences,
    Theme theme, ReminderAppearance appearance, bool sample, bool enabled, ReminderOpen open, void *context)
{
    ReminderWindow *reminder = calloc(1, sizeof *reminder);
    if (!reminder) return NULL;
    reminder->database = database;
    reminder->directory = directory;
    reminder->preferences = preferences;
    reminder->theme = theme;
    reminder->appearance = appearance;
    reminder->sample = sample;
    reminder->open = open;
    reminder->context = context;
    reminder->mouse_x = reminder->mouse_y = -1;
    reminder->offset = 24;
    reminder->dirty = true;
    read_scroll_options(reminder);
    if (!sample) {
        wchar_t side[12];
        GetPrivateProfileStringW(L"overlay", L"side", L"right", side, ARRAYSIZE(side), preferences);
        GetPrivateProfileStringW(L"overlay", L"screen", L"", reminder->screen, ARRAYSIZE(reminder->screen), preferences);
        reminder->left = wcscmp(side, L"left") == 0;
        reminder->offset = (int)GetPrivateProfileIntW(L"overlay", L"y", 24, preferences);
        reminder->offset = min(max(0, reminder->offset), 10000);
    }
    HINSTANCE module = GetModuleHandleW(NULL);
    WNDCLASSEXW type = {.cbSize = sizeof type, .lpfnWndProc = reminder_proc, .hInstance = module,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = reminder_class};
    if (!graphics_init(&reminder->graphics, directory) ||
        (!RegisterClassExW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) ||
        !CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, reminder_class, L"AniDesk · 近两日追更", WS_POPUP,
            0, 0, appearance.width, appearance.height, NULL, NULL, module, reminder)) {
        reminder_window_destroy(reminder);
        return NULL;
    }
    place_window(reminder, false);
    reminder_window_enable(reminder, enabled);
    return reminder;
}

void reminder_window_destroy(ReminderWindow *reminder)
{
    if (!reminder) return;
    if (reminder->window) DestroyWindow(reminder->window);
    free_data(&reminder->data);
    graphics_release(&reminder->graphics);
    free(reminder);
}

void reminder_window_enable(ReminderWindow *reminder, bool enabled)
{
    if (!reminder) return;
    reminder->enabled = enabled;
    if (enabled) SetTimer(reminder->window, REMINDER_TIMER, 80, NULL);
    else {
        KillTimer(reminder->window, REMINDER_TIMER);
        if (reminder->menu_open) EndMenu();
        hide_window(reminder);
    }
}

void reminder_window_show(ReminderWindow *reminder)
{
    if (!reminder || !reminder->enabled) return;
    reminder->hide_after = GetTickCount64() + 3200;
    refresh_cards(reminder);
    place_window(reminder, true);
}

void reminder_window_refresh(ReminderWindow *reminder, bool covers_changed)
{
    if (!reminder) return;
    if (covers_changed) graphics_drop_images(&reminder->graphics);
    else reminder->dirty = true;
    if (IsWindowVisible(reminder->window)) InvalidateRect(reminder->window, NULL, FALSE);
}

void reminder_window_playback_result(ReminderWindow *reminder, bool opened, const wchar_t *notice)
{
    if (!reminder) return;
    reminder->notice = opened ? NULL : notice;
    if (opened) hide_window(reminder);
    else InvalidateRect(reminder->window, NULL, FALSE);
}

void reminder_window_theme(ReminderWindow *reminder, Theme theme)
{
    if (!reminder || reminder->theme == theme) return;
    reminder->theme = theme;
    InvalidateRect(reminder->window, NULL, FALSE);
}

void reminder_window_apply(ReminderWindow *reminder, ReminderAppearance appearance)
{
    if (!reminder) return;
    bool new_style = reminder->appearance.style != appearance.style;
    stop_scroll(reminder);
    if (new_style) reminder->scroll = reminder->scroll_target = 0;
    reminder->appearance = appearance;
    place_window(reminder, false);
    InvalidateRect(reminder->window, NULL, FALSE);
}

bool reminder_paint_sample(Graphics *graphics, Theme theme, ReminderAppearance appearance, Rect area)
{
    if (width_of(area) <= 0 || height_of(area) <= 0) return false;
    ReminderWindow reminder = {.theme = theme, .appearance = appearance, .mouse_x = -1, .mouse_y = -1};
    bool ready = read_cards(&reminder.data, NULL, calendar_today(), true) == SCHEDULE_OK;
    if (ready) {
        float scale = fminf(width_of(area) / appearance.width, height_of(area) / appearance.height);
        D2D1_MATRIX_3X2_F original;
        ID2D1RenderTarget_GetTransform(graphics->target, &original);
        D2D1_MATRIX_3X2_F fit = {._11 = scale, ._22 = scale,
            ._31 = (area.left + area.right - appearance.width * scale) / 2,
            ._32 = (area.top + area.bottom - appearance.height * scale) / 2};
        ID2D1RenderTarget_SetTransform(graphics->target, &fit);
        paint_board(&reminder, graphics, (float)appearance.width, (float)appearance.height);
        ID2D1RenderTarget_SetTransform(graphics->target, &original);
    }
    free_data(&reminder.data);
    return ready;
}

bool reminder_preview(Graphics *graphics, Theme theme, ReminderStyle style, const wchar_t *path)
{
    ReminderAppearance appearance = reminder_appearance_read(NULL);
    appearance.style = style;
    IWICBitmap *bitmap = NULL;
    bool success = graphics_bitmap(graphics, (unsigned)appearance.width, (unsigned)appearance.height, &bitmap);
    if (success) {
        graphics_begin(graphics);
        const D2D1_COLOR_F transparent = {0, 0, 0, 0};
        ID2D1RenderTarget_Clear(graphics->target, &transparent);
        bool painted = reminder_paint_sample(graphics, theme, appearance, box(0, 0, (float)appearance.width, (float)appearance.height));
        success = graphics_end(graphics) && painted && graphics_save_png(graphics, bitmap, path);
    }
    if (bitmap) IWICBitmap_Release(bitmap);
    return success;
}

#include "player_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const unsigned background = 0x080b11;
static const unsigned panel = 0x121822;
static const unsigned border = 0x283140;
static const unsigned light = 0xebf1f7;
static const unsigned muted_text = 0x9ba9bb;
static const float pad = 20;

static double fraction(double value)
{
    return fmax(0., fmin(value, 1.));
}

void player_ui_layout(PlayerUi *ui, float width, float height)
{
    memset(ui->control, 0, sizeof ui->control);
    ui->episode_panel = (Rect){0};
    ui->episode_start = ui->episode_page_size = 0;
    const float header = 64, footer = 86;
    const float controls_y = height - 49;
    ui->transport = box(0, height - footer, width, footer);
    ui->video = ui->fullscreen ? box(0, 0, width, height) : box(0, header, width, fmaxf(0, height - header - footer));
    if (!ui->fullscreen) {
        float external = width < 660 ? 65 : 99;
        float page = ui->runtime_needed ? 104 : 80;
        float right = width - pad;
        ui->control[PLAYER_BACK] = box(16, 14, 36, 36);
        ui->control[PLAYER_EXTERNAL] = box(right - external, 14, external, 36);
        right -= external + 8;
        ui->control[ui->runtime_needed ? PLAYER_RUNTIME : PLAYER_PAGE] = box(right - page, 14, page, 36);
        right -= page + 8;
        ui->control[PLAYER_EPISODES] = box(right - 112, 14, 112, 36);
        if (ui->episodes_open && ui->episode_count > 0) {
            const float column_width = fminf(304, fmaxf(182, width * .36f));
            const float left = width - column_width;
            ui->video.right = left;
            ui->episode_panel = box(left, header, column_width, ui->video.bottom - header);
            const float gap = 6, row_height = 36, inset = 13;
            const int columns = column_width >= 216 ? 4 : 3;
            int rows = (int)((ui->video.bottom - header - 87) / (row_height + gap));
            rows = max(1, min(12, rows));
            ui->episode_page_size = rows * columns;
            int anchor = min(max(0, ui->episode_anchor), ui->episode_count - 1);
            ui->episode_start = (anchor / ui->episode_page_size) * ui->episode_page_size;
            float cell_width = (column_width - 2 * inset - (columns - 1) * gap) / columns;
            int visible = min(ui->episode_page_size, ui->episode_count - ui->episode_start);
            for (int i = 0; i < visible; ++i) {
                ui->control[PLAYER_EPISODE_FIRST + i] = box(left + inset + (i % columns) * (cell_width + gap),
                    header + 47 + (i / columns) * (row_height + gap), cell_width, row_height);
            }
            if (ui->episode_count > ui->episode_page_size) {
                ui->control[PLAYER_EPISODES_BACK] = box(left + inset, ui->video.bottom - 38, 38, 27);
                ui->control[PLAYER_EPISODES_FORWARD] = box(width - inset - 38, ui->video.bottom - 38, 38, 27);
            }
        }
    }
    ui->control[PLAYER_TIMELINE] = box(pad, height - 81, fmaxf(0, width - 2 * pad), 24);
    float step = width >= 660 ? 67 : 39;
    ui->control[PLAYER_PLAY] = box(pad, controls_y, 46, 36);
    ui->control[PLAYER_PREVIOUS] = box(pad + 54, controls_y, step, 36);
    ui->control[PLAYER_NEXT] = box(pad + 60 + step, controls_y, step, 36);
    if (width >= 870) {
        ui->control[PLAYER_REWIND] = box(pad + 71 + step * 2, controls_y, 61, 36);
        ui->control[PLAYER_FORWARD] = box(pad + 138 + step * 2, controls_y, 61, 36);
    }
    float right = width - pad;
    ui->control[PLAYER_FULLSCREEN] = box(right - 42, controls_y, 42, 36);
    right -= 52;
    if (width >= 560) {
        ui->control[PLAYER_VOLUME] = box(right - 81, controls_y, 81, 36);
        right -= 91;
    }
    ui->control[PLAYER_MUTE] = box(right - 38, controls_y, 38, 36);
}

int player_ui_adjacent(const PlayerUi *ui, int direction)
{
    int index = -1;
    for (int i = 0; i < ui->episode_count; ++i) {
        int episode = ui->episodes[i].number;
        if (episode > ui->episode && direction > 0) return i;
        if (episode >= ui->episode && direction < 0) break;
        if (direction < 0) index = i;
    }
    return index;
}

bool player_ui_enabled(const PlayerUi *ui, PlayerAction action)
{
    if (action <= PLAYER_NONE || action >= PLAYER_CONTROL_COUNT) return false;
    Rect rect = ui->control[action];
    if (rect.right <= rect.left || rect.bottom <= rect.top) return false;
    switch (action) {
    case PLAYER_PAGE: return ui->page_available;
    case PLAYER_EPISODES: return ui->episode_count > 0;
    case PLAYER_PREVIOUS: return player_ui_adjacent(ui, -1) >= 0;
    case PLAYER_NEXT: return player_ui_adjacent(ui, 1) >= 0;
    case PLAYER_EPISODES_BACK: return ui->episode_start > 0;
    case PLAYER_EPISODES_FORWARD: return ui->episode_start + ui->episode_page_size < ui->episode_count;
    case PLAYER_FULLSCREEN: return ui->fullscreen || (ui->has_media && !ui->page);
    case PLAYER_TIMELINE: case PLAYER_PLAY: case PLAYER_REWIND:
    case PLAYER_FORWARD: case PLAYER_VOLUME: case PLAYER_MUTE: return ui->has_media;
    default: return true;
    }
}

PlayerAction player_ui_hit(const PlayerUi *ui, float x, float y)
{
    for (PlayerAction action = PLAYER_BACK; action < PLAYER_CONTROL_COUNT; ++action) {
        Rect area = ui->control[action];
        if (x >= area.left && x < area.right && y >= area.top && y < area.bottom &&
            player_ui_enabled(ui, action)) return action;
    }
    return PLAYER_NONE;
}

double player_ui_ratio(Rect area, float x)
{
    return area.left < area.right ? fraction((x - area.left) / (area.right - area.left)) : 0;
}

static void time_text(wchar_t out[24], double seconds)
{
    unsigned total = (unsigned)fmax(0, fmin(seconds, 86400));
    if (total >= 3600) swprintf(out, 24, L"%u:%02u:%02u", total / 3600, total / 60 % 60, total % 60);
    else swprintf(out, 24, L"%02u:%02u", total / 60, total % 60);
}

static void button_face(const PlayerUi *ui, Graphics *g, PlayerAction action, unsigned accent, const wchar_t *text)
{
    Rect r = ui->control[action];
    if (r.right <= r.left) return;
    bool enabled = player_ui_enabled(ui, action);
    bool current_episode = action >= PLAYER_EPISODE_FIRST &&
        ui->episodes[ui->episode_start + (action - PLAYER_EPISODE_FIRST)].number == ui->episode;
    bool strong = enabled && (action == PLAYER_PLAY || current_episode || (action == PLAYER_EPISODES && ui->episodes_open));
    bool focus = action == ui->focus && enabled;
    bool hot = enabled && (action == ui->hover || action == ui->pressed);
    unsigned fill = strong ? (hot ? 0xd2f1f3 : accent) : hot ? 0x273345 : 0x192230;
    paint_rounded(g, r, 8, fill, focus ? accent : strong ? fill : border, focus ? 2 : 1);
    unsigned ink = strong ? background : enabled ? light : 0x6b788a;
    if (action == PLAYER_EPISODES_BACK || action == PLAYER_EPISODES_FORWARD) {
        paint_chevron(g, r, action == PLAYER_EPISODES_BACK ? CHEVRON_LEFT : CHEVRON_RIGHT, 10, ink);
    } else if (action == PLAYER_EPISODES) {
        paint_chevron(g, box(r.right - 28, r.top, 20, r.bottom - r.top),
                      ui->episodes_open ? CHEVRON_UP : CHEVRON_DOWN, 10, ink);
        r.right -= 20;
    }
    if (text) paint_text(g, r, text, ink, 13, TEXT_CENTER | TEXT_BOLD);
}

static void control_icon(const PlayerUi *ui, Graphics *g, PlayerAction action, unsigned accent)
{
    button_face(ui, g, action, accent, NULL);
    Rect r = ui->control[action];
    float x = (r.left + r.right) / 2, y = (r.top + r.bottom) / 2;
    bool enabled = player_ui_enabled(ui, action);
    unsigned ink = !enabled ? 0x687788 : action == PLAYER_PLAY ? background : light;
    if (action == PLAYER_BACK) {
        paint_line(g, x - 7, y, x + 7, y, 1.8f, ink);
        paint_line(g, x - 7, y, x - 1, y - 6, 1.8f, ink);
        paint_line(g, x - 7, y, x - 1, y + 6, 1.8f, ink);
    } else if (action == PLAYER_PLAY && !ui->paused && ui->has_media) {
        paint_rounded(g, box(x - 5.5f, y - 7, 3.5f, 14), 1, ink, ink, 0);
        paint_rounded(g, box(x + 2, y - 7, 3.5f, 14), 1, ink, ink, 0);
    } else if (action == PLAYER_PLAY) {
        const D2D1_POINT_2F points[] = {{x - 4.5f, y - 7.5f}, {x + 8, y}, {x - 4.5f, y + 7.5f}};
        paint_triangle(g, points, ink);
    } else if (action == PLAYER_PREVIOUS || action == PLAYER_NEXT) {
        int direction = action == PLAYER_NEXT ? 1 : -1;
        const D2D1_POINT_2F points[] = {{x - direction * 6, y - 6}, {x + direction * 5, y}, {x - direction * 6, y + 6}};
        paint_triangle(g, points, ink);
        paint_line(g, x + direction * 7, y - 6, x + direction * 7, y + 6, 1.7f, ink);
    } else if (action == PLAYER_MUTE) {
        const D2D1_POINT_2F speaker[] = {{x - 6, y}, {x + 1, y - 6}, {x + 1, y + 6}};
        paint_fill(g, box(x - 8, y - 3, 5, 6), ink);
        paint_triangle(g, speaker, ink);
        if (ui->muted || ui->volume == 0) {
            paint_line(g, x + 4, y - 4, x + 10, y + 3, 1.5f, ink);
            paint_line(g, x + 10, y - 4, x + 4, y + 3, 1.5f, ink);
        } else {
            paint_line(g, x + 4, y - 4, x + 8, y, 1.5f, ink);
            paint_line(g, x + 8, y, x + 4, y + 4, 1.5f, ink);
        }
    } else {
        for (int sx = -1; sx <= 1; sx += 2) {
            for (int sy = -1; sy <= 1; sy += 2) {
                float outside = ui->fullscreen ? 3 : 7;
                float inside = ui->fullscreen ? 8 : 2;
                paint_line(g, x + sx * outside, y + sy * outside, x + sx * inside, y + sy * outside, 1.6f, ink);
                paint_line(g, x + sx * outside, y + sy * outside, x + sx * outside, y + sy * inside, 1.6f, ink);
            }
        }
    }
}

static void rail(const PlayerUi *ui, Graphics *g, PlayerAction action, double value, double buffered, unsigned accent)
{
    Rect r = ui->control[action];
    float width = r.right - r.left, y = (r.top + r.bottom) / 2;
    bool enabled = player_ui_enabled(ui, action);
    bool highlighted = enabled && (ui->hover == action || ui->focus == action || ui->pressed == action);
    float offset = width * (float)fraction(value);
    float track = highlighted ? 6 : 4;
    paint_rounded(g, box(r.left, y - track / 2, width, track), 3, 0x303b4b, border, 0);
    if (!enabled) return;
    if (buffered > value)
        paint_rounded(g, box(r.left, y - track / 2, width * (float)fraction(buffered), track), 3, 0x526780, border, 0);
    if (offset > 0) paint_rounded(g, box(r.left, y - track / 2, offset, track), 3, accent, accent, 0);
    float handle = highlighted ? 12 : 8;
    paint_ellipse(g, box(r.left + offset - handle / 2, y - handle / 2, handle, handle), light, 1);
}

static unsigned theme_accent(const PlayerUi *ui)
{
    static const unsigned accents[] = {0x79e2d6, 0xc0b8ff, 0xf6acc9};
    return accents[ui->theme];
}

void player_ui_render_transport(const PlayerUi *ui, Graphics *g)
{
    unsigned accent = theme_accent(ui);
    paint_fill(g, ui->transport, panel);
    paint_fill(g, box(0, ui->transport.top, ui->transport.right, 1), border);
    double duration = ui->duration > 0 ? ui->duration : 1;
    rail(ui, g, PLAYER_TIMELINE, ui->elapsed / duration, ui->buffered / duration, accent);
    control_icon(ui, g, PLAYER_PLAY, accent);
    if (ui->transport.right >= 660) {
        button_face(ui, g, PLAYER_PREVIOUS, accent, L"上一集");
        button_face(ui, g, PLAYER_NEXT, accent, L"下一集");
    } else {
        control_icon(ui, g, PLAYER_PREVIOUS, accent);
        control_icon(ui, g, PLAYER_NEXT, accent);
    }
    button_face(ui, g, PLAYER_REWIND, accent, L"−10 秒");
    button_face(ui, g, PLAYER_FORWARD, accent, L"+10 秒");
    wchar_t current[24], total[24], caption[60];
    time_text(current, ui->elapsed);
    time_text(total, ui->duration);
    swprintf(caption, ARRAYSIZE(caption), L"%ls  /  %ls", current, total);
    float text_x = fmaxf(ui->control[PLAYER_NEXT].right, ui->control[PLAYER_FORWARD].right) + 14;
    paint_text(g, box(text_x, ui->transport.bottom - 49,
        fmaxf(0, ui->control[PLAYER_MUTE].left - text_x - 6), 36), caption, light, 14, 0);
    control_icon(ui, g, PLAYER_MUTE, accent);
    if (ui->control[PLAYER_VOLUME].right) rail(ui, g, PLAYER_VOLUME, ui->muted ? 0 : ui->volume, 0, accent);
    control_icon(ui, g, PLAYER_FULLSCREEN, accent);
}

static void render_episodes(const PlayerUi *ui, Graphics *g, unsigned accent)
{
    Rect pane = ui->episode_panel;
    paint_fill(g, pane, panel);
    paint_fill(g, box(pane.left, pane.top, 1, pane.bottom - pane.top), border);
    paint_text(g, box(pane.left + 13, pane.top + 7, 60, 34), L"选集", light, 16, TEXT_BOLD);
    wchar_t caption[32];
    swprintf(caption, ARRAYSIZE(caption), L"共 %d 集", ui->episode_count);
    paint_text(g, box(pane.left + 70, pane.top + 7, pane.right - pane.left - 83, 34), caption, muted_text, 12, 0);
    int visible = min(ui->episode_page_size, ui->episode_count - ui->episode_start);
    for (int i = 0; i < visible; ++i) {
        swprintf(caption, ARRAYSIZE(caption), L"%d", ui->episodes[ui->episode_start + i].number);
        button_face(ui, g, (PlayerAction)(PLAYER_EPISODE_FIRST + i), accent, caption);
    }
    if (ui->episode_count > ui->episode_page_size) {
        int pages = (ui->episode_count + ui->episode_page_size - 1) / ui->episode_page_size;
        swprintf(caption, ARRAYSIZE(caption), L"%d / %d", ui->episode_start / ui->episode_page_size + 1, pages);
        button_face(ui, g, PLAYER_EPISODES_BACK, accent, NULL);
        button_face(ui, g, PLAYER_EPISODES_FORWARD, accent, NULL);
        paint_text(g, box(pane.left + 53, pane.bottom - 38, pane.right - pane.left - 106, 27),
                   caption, muted_text, 12, TEXT_CENTER);
    }
}

void player_ui_render(PlayerUi *ui, Graphics *g, float width, float height)
{
    player_ui_layout(ui, width, height);
    paint_fill(g, box(0, 0, width, height), background);
    if (ui->preview_image) paint_picture(g, ui->video, NULL, ui->preview_image, 0, .38f);
    if (ui->fullscreen) return;

    unsigned accent = theme_accent(ui);
    paint_fill(g, box(0, 0, width, ui->video.top), panel);
    paint_fill(g, box(0, ui->video.top - 1, width, 1), border);
    float text_width = fmaxf(0, ui->control[PLAYER_EPISODES].left - 74);
    paint_text(g, box(64, 7, text_width, 27), ui->title, light, 18, TEXT_BOLD);
    paint_text(g, box(64, 33, text_width, 23), ui->status, muted_text, 12, 0);
    control_icon(ui, g, PLAYER_BACK, accent);
    wchar_t episode[30] = L"选集";
    if (ui->episode) swprintf(episode, ARRAYSIZE(episode), L"第 %d 集", ui->episode);
    button_face(ui, g, PLAYER_EPISODES, accent, episode);
    button_face(ui, g, PLAYER_PAGE, accent, ui->page ? L"回到播放器" : L"原网页");
    button_face(ui, g, PLAYER_EXTERNAL, accent, width < 660 ? L"浏览器" : L"浏览器打开");
    button_face(ui, g, PLAYER_RUNTIME, accent, L"获取 WebView2");
    if (ui->episode_panel.right) render_episodes(ui, g, accent);
}

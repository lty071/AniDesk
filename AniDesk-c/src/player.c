#include "player.h"
#include "age_source.h"
#include "browser_bridge.h"
#include "player_ui.h"

#include <WebView2.h>
#include <limits.h>
#include <math.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windowsx.h>

enum { PLAYER_TIMER = 1, PLAYER_POINTER_TIMER, PLAYER_LICENSE = 0x160, PLAYER_SHORTCUT = WM_APP + 1 };
enum { MAX_PLAYER_EPISODES = 4096 };
static const wchar_t player_class[] = L"AniDesk.C.Player";
static const wchar_t cover_class[] = L"AniDesk.C.Player.Cover";
static const wchar_t transport_class[] = L"AniDesk.C.Player.Transport";
static const wchar_t runtime_site[] = L"https://developer.microsoft.com/microsoft-edge/webview2/#download-section";
static const wchar_t get_sample[] = L"globalThis.__anideskCPlaybackV1?.sample()";
static const wchar_t get_episodes[] = L"globalThis.__anideskCPlaybackV1?.episodes()";
static const wchar_t restore_page[] = L"globalThis.__anideskCPlaybackV1?.restore()";

typedef struct {
    int media;
    unsigned projection;
    double document, duration, position, area, covered, buffered, volume;
    bool paused, ended, muted, frame_ready, wait_for_click;
} MediaSample;

typedef struct {
    ICoreWebView2Frame2 *frame;
    ICoreWebView2Frame7 *children;
    EventRegistrationToken child_token;
    unsigned serial, parent, parent_serial;
    bool pending, child_hook, observer_ready;
    MediaSample media, previous;
    ULONGLONG reported_at;
} MediaSlot;

typedef struct {
    LONG references;
    HWND window, owner, cover, transport;
    UINT changed;
    PlayerUi ui;
    Graphics graphics, transport_graphics;
    wchar_t title[222];
    WINDOWPLACEMENT restored;
    LONG_PTR restored_style, restored_exstyle;
    POINT fullscreen_pointer;
    ULONGLONG transport_until;
    double slider_value;
    ULONGLONG control_hold;
    wchar_t *database, *directory, *id, *script;
    sqlite3 *sample_db;
    sqlite3_stmt *sample_row, *episode_row;
    wchar_t url[2049], route[2049];
    bool series_entry, series_page, opened_episode;
    int requested_episode;
    UINT64 navigation;
    PlayerEpisode episodes[MAX_PLAYER_EPISODES];
    unsigned episode_checks;
    ULONGLONG last_episode_check;
    bool episode_pending;
    unsigned epoch, next_slot;
    unsigned stamp, next_stamp, display_slot, display_serial;
    int display_media;
    double display_document;
    bool displayed, frame_ready;
    ULONGLONG projection_requested;
    ICoreWebView2Controller *controller;
    ICoreWebView2 *view;
    ICoreWebView2_4 *frames;
    ICoreWebView2_8 *audio;
    bool audio_state_known, audio_muted;
    EventRegistrationToken start_token, finish_token, popup_token, permission_token, frame_token, download_token, key_token;
    bool start_hook, finish_hook, popup_hook, permission_hook, frame_hook, download_hook, key_hook;
    MediaSlot slots[32];
    bool ready, seek_pending, ended_written, waiting_feedback;
    double resume_position, last_position;
    ULONGLONG last_write, route_started;
} Player;

typedef HRESULT (WINAPI *CreateEnvironment)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *,
                                           ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
typedef HRESULT (WINAPI *FindBrowserVersion)(PCWSTR, LPWSTR *);

static const GUID iid_view4 = {0x20d02d59,0x6df2,0x42dc,{0xbd,0x06,0xf9,0x8a,0x69,0x4b,0x13,0x02}};
static const GUID iid_view8 = {0xe9632730,0x6e1e,0x43ab,{0xb7,0xb8,0x7b,0x2c,0x9e,0x62,0xe0,0x94}};
static const GUID iid_frame2 = {0x7a6a5834,0xd185,0x4dbf,{0xb6,0x3f,0x4a,0x9b,0xc4,0x31,0x07,0xd4}};
static const GUID iid_frame7 = {0x3598cfa2,0xd85d,0x5a9f,{0x92,0x28,0x4d,0xde,0x1f,0x59,0xec,0x64}};

static Player *player_retain(Player *player)
{
    InterlockedIncrement(&player->references);
    return player;
}

static void player_release(Player *player)
{
    if (InterlockedDecrement(&player->references)) return;
    free(player->database);
    free(player->directory);
    free(player->id);
    free(player->script);
    sqlite3_finalize(player->sample_row);
    sqlite3_finalize(player->episode_row);
    sqlite3_close(player->sample_db);
    graphics_release(&player->graphics);
    graphics_release(&player->transport_graphics);
    free(player);
}

/* WebView2 retains each COM handler until its operation or subscription is finished. */
#define HANDLER(Name, Interface, Arg1, Arg2, D1, D2, D3, B1, B2, B3, B4, B5, B6, B7, B8)             \
    typedef struct { Interface iface; LONG refs; Player *player; unsigned epoch, slot, serial; } Name##Handler; \
    static HRESULT Name##_call(Name##Handler *handler, Arg1 first, Arg2 second);                        \
    static HRESULT STDMETHODCALLTYPE Name##_query(Interface *self, REFIID id, void **out)              \
    {                                                                                                 \
        static const GUID iid = {D1,D2,D3,{B1,B2,B3,B4,B5,B6,B7,B8}};                                  \
        if (!out) return E_POINTER;                                                                    \
        *out = NULL;                                                                                  \
        if (!IsEqualIID(id, &IID_IUnknown) && !IsEqualIID(id, &iid)) return E_NOINTERFACE;               \
        *out = self;                                                                                  \
        self->lpVtbl->AddRef(self);                                                                   \
        return S_OK;                                                                                  \
    }                                                                                                 \
    static ULONG STDMETHODCALLTYPE Name##_addref(Interface *self)                                    \
    { return (ULONG)InterlockedIncrement(&((Name##Handler *)self)->refs); }                             \
    static ULONG STDMETHODCALLTYPE Name##_release(Interface *self)                                   \
    {                                                                                                 \
        Name##Handler *handler = (Name##Handler *)self;                                                \
        LONG count = InterlockedDecrement(&handler->refs);                                           \
        if (!count) { player_release(handler->player); free(handler); }                              \
        return (ULONG)count;                                                                          \
    }                                                                                                 \
    static HRESULT STDMETHODCALLTYPE Name##_invoke(Interface *self, Arg1 first, Arg2 second)          \
    { return Name##_call((Name##Handler *)self, first, second); }                                       \
    static Interface *Name##_make(Player *player, unsigned slot)                                      \
    {                                                                                                 \
        static Interface##Vtbl table = {Name##_query, Name##_addref, Name##_release, Name##_invoke};  \
        Name##Handler *handler = calloc(1, sizeof *handler);                                          \
        if (!handler) return NULL;                                                                    \
        handler->iface.lpVtbl = &table;                                                               \
        handler->refs = 1;                                                                           \
        handler->player = player_retain(player);                                                      \
        handler->epoch = player->epoch;                                                               \
        handler->slot = slot;                                                                         \
        handler->serial = player->slots[slot].serial;                                                 \
        return &handler->iface;                                                                       \
    }

HANDLER(environment, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *,
        0x4e8a3389,0xc9d8,0x4bd2,0xb6,0xb5,0x12,0x4f,0xee,0x6c,0xc1,0x4d)
HANDLER(controller, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *,
        0x6c4819f3,0xc9b7,0x4260,0x81,0x27,0xc9,0xf5,0xbd,0xe7,0xf6,0x8c)
HANDLER(script, ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR,
        0x49511172,0xcc67,0x4bca,0x99,0x23,0x13,0x71,0x12,0xf4,0xc4,0xcc)
HANDLER(episode_list, ICoreWebView2ExecuteScriptCompletedHandler, HRESULT, LPCWSTR,
        0x49511172,0xcc67,0x4bca,0x99,0x23,0x13,0x71,0x12,0xf4,0xc4,0xcc)
HANDLER(nav_start, ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *,
        0x9adbe429,0xf36d,0x432b,0x9d,0xdc,0xf8,0x88,0x1f,0xbd,0x76,0xe3)
HANDLER(nav_done, ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *,
        0xd33a35bf,0x1c49,0x4f98,0x93,0xab,0x00,0x6e,0x05,0x33,0xfe,0x1c)
HANDLER(popup, ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *,
        0xd4c185fe,0xc81c,0x4989,0x97,0xaf,0x2d,0x3f,0xa7,0xab,0x56,0x51)
HANDLER(permission, ICoreWebView2PermissionRequestedEventHandler, ICoreWebView2 *, ICoreWebView2PermissionRequestedEventArgs *,
        0x15e1c6a3,0xc72a,0x4df3,0x91,0xd7,0xd0,0x97,0xfb,0xec,0x6b,0xfd)
HANDLER(frame, ICoreWebView2FrameCreatedEventHandler, ICoreWebView2 *, ICoreWebView2FrameCreatedEventArgs *,
        0x38059770,0x9baa,0x11eb,0xa8,0xb3,0x02,0x42,0xac,0x13,0x00,0x03)
HANDLER(child_frame, ICoreWebView2FrameChildFrameCreatedEventHandler, ICoreWebView2Frame *, ICoreWebView2FrameCreatedEventArgs *,
        0x569e40e7,0x46b7,0x563d,0x83,0xae,0x10,0x73,0x15,0x56,0x64,0xd7)
HANDLER(download, ICoreWebView2DownloadStartingEventHandler, ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *,
        0xefedc989,0xc396,0x41ca,0x83,0xf7,0x07,0xf8,0x45,0xa5,0x57,0x24)
HANDLER(shortcut, ICoreWebView2AcceleratorKeyPressedEventHandler, ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs *,
        0xb29c7e28,0xfa79,0x41a8,0x8e,0x44,0x65,0x81,0x1c,0x76,0xdc,0xb2)

static void *resource_bytes(unsigned id, DWORD *length)
{
    HMODULE app = GetModuleHandleW(NULL);
    HRSRC resource = FindResourceW(app, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL loaded = resource ? LoadResource(app, resource) : NULL;
    *length = resource ? SizeofResource(app, resource) : 0;
    return loaded ? LockResource(loaded) : NULL;
}

static wchar_t *resource_text(unsigned id)
{
    DWORD length;
    void *bytes = resource_bytes(id, &length);
    int count = bytes ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, (int)length, NULL, 0) : 0;
    wchar_t *text = count > 0 ? malloc(((size_t)count + 1) * sizeof *text) : NULL;
    if (text) {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes, (int)length, text, count);
        text[count] = 0;
    }
    return text;
}

static wchar_t *observer_script(void)
{
    wchar_t *core = resource_text(308), *watch = resource_text(309);
    wchar_t *script_text = NULL;
    if (core && watch) {
        size_t size = wcslen(core) + wcslen(watch) + 64;
        script_text = malloc(size * sizeof *script_text);
        if (script_text) swprintf(script_text, size, L"if(!globalThis.__anideskCPlaybackV1){%ls}\n%ls", core, watch);
    }
    free(core); free(watch);
    return script_text;
}

static bool player_directory(const wchar_t *path)
{
    if (CreateDirectoryW(path, NULL)) return true;
    DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

static bool verify_loader(HANDLE file, const void *bytes, DWORD size)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info) || info.nFileSizeHigh || info.nFileSizeLow != size ||
        info.nNumberOfLinks != 1 || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return false;
    const unsigned char *expected = bytes;
    unsigned char buffer[4096];
    for (DWORD offset = 0; offset < size;) {
        DWORD count = min((DWORD)sizeof buffer, size - offset), read = 0;
        if (!ReadFile(file, buffer, count, &read, NULL) || read != count || memcmp(expected + offset, buffer, count)) return false;
        offset += count;
    }
    return true;
}

static HMODULE player_loader(const wchar_t *path)
{
    static HMODULE loaded;
    if (loaded) return loaded;
    DWORD size;
    const void *bytes = resource_bytes(306, &size);
    if (!bytes || !size) return NULL;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND) {
        HANDLE created = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (created == INVALID_HANDLE_VALUE) return NULL;
        DWORD written = 0;
        bool saved = WriteFile(created, bytes, size, &written, NULL) && written == size && FlushFileBuffers(created);
        CloseHandle(created);
        if (!saved) { DeleteFileW(path); return NULL; }
        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    }
    if (file == INVALID_HANDLE_VALUE) return NULL;
    if (verify_loader(file, bytes, size)) loaded = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    CloseHandle(file);
    return loaded;
}

static void repaint_transport(Player *player)
{
    if (player->transport && IsWindowVisible(player->transport)) InvalidateRect(player->transport, NULL, FALSE);
}

static void repaint_player(Player *player)
{
    if (player->window && !player->ui.fullscreen) InvalidateRect(player->window, NULL, FALSE);
    repaint_transport(player);
}

static void set_status(Player *player, const wchar_t *message)
{
    if (wcscmp(player->ui.status, message) == 0) return;
    swprintf(player->ui.status, ARRAYSIZE(player->ui.status), L"%ls", message);
    repaint_player(player);
    if (player->cover) InvalidateRect(player->cover, NULL, FALSE);
}

static UINT player_dpi(HWND window)
{
    UINT dpi = GetDpiForWindow(window);
    return dpi ? dpi : 96;
}

static void update_audio_gate(Player *player)
{
    BOOL muted = !player->ui.page && (!player->displayed || !player->frame_ready);
    if (!player->audio || (player->audio_state_known && player->audio_muted == (muted != FALSE))) return;
    if (SUCCEEDED(ICoreWebView2_8_put_IsMuted(player->audio, muted))) {
        player->audio_muted = muted != FALSE;
        player->audio_state_known = true;
    }
}

static void show_cover(Player *player)
{
    if (!player->cover) return;
    bool covered = !player->ui.page && !player->displayed;
    if (covered) update_audio_gate(player);
    SetWindowPos(player->cover, HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (covered ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (!covered) update_audio_gate(player);
    if (player->transport && IsWindowVisible(player->transport))
        SetWindowPos(player->transport, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void show_transport(Player *player, bool visible)
{
    if (!player->transport || (IsWindowVisible(player->transport) != FALSE) == visible) return;
    SetWindowPos(player->transport, HWND_TOP, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
    if (visible) InvalidateRect(player->transport, NULL, FALSE);
    else player->ui.hover = PLAYER_NONE;
}

static void poll_fullscreen_pointer(Player *player)
{
    POINT next;
    if (!player->ui.fullscreen || !GetCursorPos(&next)) return;
    POINT last = player->fullscreen_pointer;
    player->fullscreen_pointer = next;
    ULONGLONG now = GetTickCount64();
    RECT client;
    GetClientRect(player->window, &client);
    bool inside = ScreenToClient(player->window, &next) && PtInRect(&client, next);
    bool active = GetForegroundWindow() == player->window;
    if (active && inside && (last.x != player->fullscreen_pointer.x || last.y != player->fullscreen_pointer.y))
        player->transport_until = now + 2100;
    show_transport(player, active && (player->ui.pressed || (inside && now < player->transport_until)));
}

static void resize_player(Player *player)
{
    RECT area;
    GetClientRect(player->window, &area);
    float scale = player_dpi(player->window) / 96.f;
    player_ui_layout(&player->ui, area.right / scale, area.bottom / scale);
    Rect view = player->ui.video;
    area.right = (LONG)lroundf(view.right * scale);
    area.top = (LONG)lroundf(view.top * scale);
    area.bottom = (LONG)lroundf(view.bottom * scale);
    if (player->controller) ICoreWebView2Controller_put_Bounds(player->controller, area);
    if (player->cover) {
        MoveWindow(player->cover, area.left, area.top, area.right - area.left, max(0, area.bottom - area.top), TRUE);
        show_cover(player);
    }
    if (player->transport) {
        Rect bar = player->ui.transport;
        int top = max(0, (int)lroundf(bar.top * scale)), bottom = (int)lroundf(bar.bottom * scale);
        SetWindowPos(player->transport, NULL, 0, top, (int)lroundf(bar.right * scale), bottom - top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (!player->ui.fullscreen) show_transport(player, true);
    }
    InvalidateRect(player->window, NULL, FALSE);
    repaint_transport(player);
}

static const wchar_t *series_digits(const wchar_t *url)
{
    const wchar_t *path = wcsstr(url, L"/play/");
    if (path) return path + 6;
    path = wcsstr(url, L"/detail/");
    return path ? path + 8 : NULL;
}

static bool same_series(const wchar_t *first, const wchar_t *second)
{
    const wchar_t *a = series_digits(first), *b = series_digits(second);
    if (!a || !b) return false;
    size_t length = wcsspn(a, L"0123456789");
    return length && length == wcsspn(b, L"0123456789") && wcsncmp(a, b, length) == 0;
}

static bool same_media(const MediaSample *a, const MediaSample *b)
{
    return a->media == b->media && a->document == b->document;
}

static bool current_sample(const MediaSlot *slot, ULONGLONG now)
{
    return slot->media.media && now - slot->reported_at <= 3500 && !same_media(&slot->media, &slot->previous);
}

static MediaSlot *active_media(Player *player)
{
    MediaSlot *chosen = NULL;
    ULONGLONG now = GetTickCount64();
    if (player->stamp) {
        MediaSlot *selected = &player->slots[player->display_slot];
        if (selected->serial == player->display_serial && selected->media.media == player->display_media &&
            selected->media.document == player->display_document && current_sample(selected, now)) return selected;
    }
    for (size_t i = 0; i < ARRAYSIZE(player->slots); ++i) {
        MediaSlot *slot = &player->slots[i];
        if (!current_sample(slot, now)) continue;
        bool active = slot->media.covered >= 1 || !slot->media.paused;
        bool incumbent = chosen && (chosen->media.covered >= 1 || !chosen->media.paused);
        if (!chosen || (active && !incumbent) ||
            (active == incumbent && (slot->media.area > chosen->media.area ||
                (slot->media.area == chosen->media.area && slot->media.covered > chosen->media.covered)))) chosen = slot;
    }
    return chosen;
}

static void save_position(Player *player, bool force)
{
    if (!*player->route || player->ended_written) return;
    MediaSlot *slot = active_media(player);
    if (!slot) return;
    const MediaSample *media = &slot->media;
    if (media->covered < 1 || media->position > 86400 || (player->seek_pending && media->position < 4)) return;
    ULONGLONG now = GetTickCount64();
    bool complete = media->ended && media->covered >= .8 * media->duration;
    if (!complete && fabs(media->position - player->last_position) < .75) return;
    if (!force && !complete && player->last_write && now - player->last_write < 8000 && !media->paused) return;
    if (!browser_record_local(player->database, player->id, player->route, media->position, complete)) return;
    player->last_position = media->position;
    player->last_write = now;
    player->ended_written = complete;
    wchar_t label[120];
    if (complete) swprintf(label, ARRAYSIZE(label), L"已标记看完");
    else {
        int seconds = (int)media->position;
        swprintf(label, ARRAYSIZE(label), L"已记录至 %02d:%02d", seconds / 60, seconds % 60);
    }
    set_status(player, label);
    if (player->owner) PostMessageW(player->owner, player->changed, 0, 0);
}

static void release_slot(MediaSlot *slot)
{
    if (slot->children) {
        if (slot->child_hook) ICoreWebView2Frame7_remove_FrameCreated(slot->children, slot->child_token);
        ICoreWebView2Frame7_Release(slot->children);
    }
    if (slot->frame) ICoreWebView2Frame2_Release(slot->frame);
    *slot = (MediaSlot){0};
}

static HRESULT run_script(Player *player, MediaSlot *slot, LPCWSTR code,
                          ICoreWebView2ExecuteScriptCompletedHandler *handler);

static void clear_projection(Player *player, bool restore)
{
    if (!player->stamp) return;
    player->stamp = 0;
    player->displayed = false;
    player->frame_ready = false;
    show_cover(player);
    if (!restore || !player->view) return;
    for (size_t i = 0; i < ARRAYSIZE(player->slots); ++i) {
        MediaSlot *slot = &player->slots[i];
        if (slot->observer_ready && (i == 0 || slot->frame)) run_script(player, slot, restore_page, NULL);
    }
}

static void reset_route(Player *player, const wchar_t *url, bool new_document)
{
    if (!new_document && wcscmp(url, player->route) == 0) return;
    save_position(player, true);
    clear_projection(player, !new_document);
    ++player->epoch;
    for (size_t i = 0; i < ARRAYSIZE(player->slots); ++i) {
        MediaSlot *slot = &player->slots[i];
        if (new_document && i) release_slot(slot);
        else {
            slot->previous = slot->media;
            slot->media = (MediaSample){0};
            slot->pending = false;
            if (new_document) slot->observer_ready = false;
        }
    }
    player->ui.has_media = false;
    player->ui.elapsed = player->ui.duration = player->ui.buffered = 0;
    player->control_hold = 0;
    player->ended_written = false;
    player->waiting_feedback = false;
    player->last_write = 0;
    player->last_position = 0;
    player->route_started = GetTickCount64();
    player->episode_pending = false;
    player->episode_checks = 0;
    const wchar_t *old_suffix = wcsrchr(player->route, L'/'), *new_suffix = wcsrchr(url, L'/');
    if (!old_suffix || !new_suffix || old_suffix - player->route != new_suffix - url ||
        wcsncmp(player->route, url, (size_t)(new_suffix - url)) != 0) {
        player->ui.episode_count = player->ui.episode_anchor = 0;
        if (player->ui.episodes_open) {
            player->ui.episodes_open = false;
            resize_player(player);
        }
    }
    wcscpy(player->route, url);
    player->ui.episode = 0;
    if (*url) browser_episode(url, &player->ui.episode, NULL);
    if (wcscmp(url, player->url) != 0) player->seek_pending = false;
    if (*url) set_status(player, L"正在载入视频…");
}

static bool prepare_sample_reader(Player *player)
{
    const char sql[] = "SELECT json_extract(?1,'$.media'),json_extract(?1,'$.document'),json_extract(?1,'$.duration'),"
        " json_extract(?1,'$.position'),json_extract(?1,'$.area'),json_extract(?1,'$.covered'),"
        " json_extract(?1,'$.paused'),json_extract(?1,'$.ended'),json_extract(?1,'$.projection'),"
        " json_extract(?1,'$.buffered'),json_extract(?1,'$.volume'),json_extract(?1,'$.muted'),"
        " json_extract(?1,'$.waitForClick'),json_extract(?1,'$.frameReady') WHERE json_valid(?1) AND json_type(?1)='object'"
        " AND json_type(?1,'$.media')='integer' AND json_extract(?1,'$.media') BETWEEN 0 AND 2147483647"
        " AND json_type(?1,'$.projection')='integer' AND json_extract(?1,'$.projection') BETWEEN 0 AND 2147483647"
        " AND (json_extract(?1,'$.media')=0 OR ("
        " json_type(?1,'$.duration') IN ('integer','real') AND json_type(?1,'$.position') IN ('integer','real')"
        " AND json_type(?1,'$.covered') IN ('integer','real') AND json_type(?1,'$.area')='integer'"
        " AND json_type(?1,'$.document') IN ('integer','real')"
        " AND json_type(?1,'$.buffered') IN ('integer','real') AND json_type(?1,'$.volume') IN ('integer','real')"
        " AND json_type(?1,'$.paused') IN ('true','false') AND json_type(?1,'$.ended') IN ('true','false')"
        " AND json_type(?1,'$.muted') IN ('true','false') AND json_type(?1,'$.waitForClick') IN ('true','false')"
        " AND json_type(?1,'$.frameReady') IN ('true','false')))";
    return sqlite3_open(":memory:", &player->sample_db) == SQLITE_OK &&
        sqlite3_prepare_v2(player->sample_db, sql, -1, &player->sample_row, NULL) == SQLITE_OK &&
        sqlite3_prepare_v2(player->sample_db, "SELECT value FROM json_each(?1) WHERE type='text'", -1, &player->episode_row, NULL) == SQLITE_OK;
}

static bool parse_sample(sqlite3_stmt *row, LPCWSTR result, MediaSample *media)
{
    if (!row || !result || !*result || wcslen(result) > 1024 || wcscmp(result, L"null") == 0) return false;
    bool ok = sqlite3_bind_text16(row, 1, result, -1, SQLITE_STATIC) == SQLITE_OK && sqlite3_step(row) == SQLITE_ROW;
    if (ok) {
        *media = (MediaSample){.media = sqlite3_column_int(row, 0), .projection = (unsigned)sqlite3_column_int(row, 8),
            .document = sqlite3_column_double(row, 1), .duration = sqlite3_column_double(row, 2),
            .position = sqlite3_column_double(row, 3), .area = sqlite3_column_double(row, 4), .covered = sqlite3_column_double(row, 5),
            .paused = sqlite3_column_int(row, 6) != 0, .ended = sqlite3_column_int(row, 7) != 0,
            .buffered = sqlite3_column_double(row, 9), .volume = sqlite3_column_double(row, 10),
            .muted = sqlite3_column_int(row, 11) != 0, .wait_for_click = sqlite3_column_int(row, 12) != 0,
            .frame_ready = sqlite3_column_int(row, 13) != 0};
        ok = !media->media || (isfinite(media->document) && media->document > 0 && media->document <= 1e15 &&
            isfinite(media->duration) && media->duration >= 120 && media->duration <= 86400 &&
            isfinite(media->position) && media->position >= 0 && media->position <= media->duration + 1 &&
            isfinite(media->covered) && media->covered >= 0 && media->covered <= media->duration + 1 &&
            isfinite(media->buffered) && media->buffered >= 0 && media->buffered <= media->duration + 2 &&
            isfinite(media->volume) && media->volume >= 0 && media->volume <= 1 &&
            media->area >= 0 && media->area <= 100000000);
    }
    sqlite3_reset(row);
    sqlite3_clear_bindings(row);
    return ok;
}

static HRESULT script_call(scriptHandler *handler, HRESULT result, LPCWSTR json)
{
    Player *player = handler->player;
    MediaSlot *slot = &player->slots[handler->slot];
    if (!player->window || player->epoch != handler->epoch || slot->serial != handler->serial) return S_OK;
    slot->pending = false;
    MediaSample sample;
    slot->observer_ready = SUCCEEDED(result) && parse_sample(player->sample_row, json, &sample);
    if (slot->observer_ready) {
        slot->media = sample;
        slot->reported_at = GetTickCount64();
    } else slot->media = (MediaSample){0};
    return S_OK;
}

static HRESULT run_script(Player *player, MediaSlot *slot, LPCWSTR code, ICoreWebView2ExecuteScriptCompletedHandler *handler)
{
    if (slot == &player->slots[0]) return ICoreWebView2_ExecuteScript(player->view, code, handler);
    return ICoreWebView2Frame2_ExecuteScript(slot->frame, code, handler);
}

static void collect_sample(Player *player, unsigned index)
{
    MediaSlot *slot = &player->slots[index];
    if (slot->pending) return;
    ICoreWebView2ExecuteScriptCompletedHandler *handler = script_make(player, index);
    if (!handler) return;
    slot->pending = true;
    if (FAILED(run_script(player, slot, slot->observer_ready ? get_sample : player->script, handler))) slot->pending = false;
    ICoreWebView2ExecuteScriptCompletedHandler_Release(handler);
}

static void show_series_page(Player *player)
{
    player->ui.page = true;
    show_cover(player);
    wchar_t message[90];
    if (player->requested_episode > 0)
        swprintf(message, ARRAYSIZE(message), L"AGE 暂未列出第 %d 集，可以在原网页查看可用集数", player->requested_episode);
    else wcscpy(message, L"已打开 AGE 作品页，可以查看网站提供的集数");
    set_status(player, message);
}

static void resolve_series_episode(Player *player, HRESULT result, LPCWSTR json)
{
    if (player->ui.page) return;
    wchar_t address[2049], route[2049];
    size_t size = json ? wcslen(json) : 0;
    if (SUCCEEDED(result) && size > 2 && size < 128 && json[0] == L'"' && json[size - 1] == L'"' &&
        wcsncmp(json + 1, L"/play/", 6) == 0) {
        swprintf(address, ARRAYSIZE(address), L"https://www.agedm.io%.*ls", (int)size - 2, json + 1);
        int episode = 0;
        if (browser_episode(address, &episode, route) && same_series(route, player->url) &&
            (!player->requested_episode || episode == player->requested_episode) &&
            SUCCEEDED(ICoreWebView2_Navigate(player->view, route))) {
            player->ready = false;
            return;
        }
    }
    if (player->episode_checks >= 3) show_series_page(player);
}

static HRESULT episode_list_call(episode_listHandler *handler, HRESULT result, LPCWSTR json)
{
    Player *player = handler->player;
    if (!player->window || player->epoch != handler->epoch) return S_OK;
    player->episode_pending = false;
    if (player->series_page) { resolve_series_episode(player, result, json); return S_OK; }
    if (FAILED(result) || !json || *json != L'[' || wcslen(json) > MAX_PLAYER_EPISODES * 9u + 2u) return S_OK;
    sqlite3_stmt *row = player->episode_row;
    int count = 0, previous = 0;
    bool changed = false;
    if (sqlite3_bind_text16(row, 1, json, -1, SQLITE_STATIC) == SQLITE_OK) {
        while (count < MAX_PLAYER_EPISODES && sqlite3_step(row) == SQLITE_ROW) {
            const wchar_t *suffix = sqlite3_column_text16(row, 0);
            if (!suffix) continue;
            size_t length = wcsspn(suffix, L"0123456789");
            if (!length || length > 6 || suffix[length] || sqlite3_column_bytes16(row, 0) != (int)(length * sizeof(wchar_t))) continue;
            int number = (int)wcstol(suffix, NULL, 10);
            if (number <= previous || number > 100000) continue;
            changed |= count >= player->ui.episode_count || wcscmp(player->episodes[count].suffix, suffix) != 0;
            player->episodes[count].number = previous = number;
            wcscpy(player->episodes[count++].suffix, suffix);
        }
    }
    sqlite3_reset(row);
    sqlite3_clear_bindings(row);
    if (!count || (!changed && player->ui.episode_count == count)) return S_OK;
    bool resized = player->ui.episodes_open && player->ui.episode_count != count;
    player->ui.episode_count = count;
    if (resized) resize_player(player);
    else repaint_player(player);
    return S_OK;
}

static void poll_episodes(Player *player)
{
    ULONGLONG now = GetTickCount64();
    if (player->episode_pending || !player->slots[0].observer_ready || player->episode_checks >= (player->series_page ? 3u : 5u) ||
        (player->episode_checks && now - player->last_episode_check < 1400)) return;
    ICoreWebView2ExecuteScriptCompletedHandler *handler = episode_list_make(player, 0);
    if (!handler) return;
    player->last_episode_check = now;
    ++player->episode_checks;
    wchar_t lookup[110];
    if (player->series_page) swprintf(lookup, ARRAYSIZE(lookup), L"globalThis.__anideskCPlaybackV1?.episodeFromDetail(%d)", player->requested_episode);
    player->episode_pending = SUCCEEDED(run_script(player, &player->slots[0], player->series_page ? lookup : get_episodes, handler));
    ICoreWebView2ExecuteScriptCompletedHandler_Release(handler);
    if (player->series_page && !player->episode_pending && player->episode_checks >= 3) show_series_page(player);
}

static void request_projection(Player *player, MediaSlot *source)
{
    unsigned path[ARRAYSIZE(player->slots)], length = 0;
    MediaSlot *node = source;
    while (node != &player->slots[0]) {
        if (length >= ARRAYSIZE(path) || node->parent >= ARRAYSIZE(player->slots)) return;
        MediaSlot *parent = &player->slots[node->parent];
        if (parent->serial != node->parent_serial || (node->parent && !parent->frame)) return;
        path[length++] = node->parent;
        node = parent;
    }
    wchar_t expect[90], present[100];
    swprintf(expect, ARRAYSIZE(expect), L"globalThis.__anideskCPlaybackV1?.expect(%u)", player->stamp);
    while (length) run_script(player, &player->slots[path[--length]], expect, NULL);
    swprintf(present, ARRAYSIZE(present), L"globalThis.__anideskCPlaybackV1?.present(%d,%u)", source->media.media, player->stamp);
    run_script(player, source, present, NULL);
}

static void update_projection(Player *player, MediaSlot *source)
{
    if (player->ui.page) return;
    if (!source) { clear_projection(player, true); return; }
    unsigned index = (unsigned)(source - player->slots);
    if (!player->stamp || player->display_slot != index || player->display_serial != source->serial ||
        player->display_media != source->media.media || player->display_document != source->media.document) {
        clear_projection(player, true);
        player->next_stamp = player->next_stamp == INT_MAX ? 1 : player->next_stamp + 1;
        player->stamp = player->next_stamp;
        player->display_slot = index;
        player->display_serial = source->serial;
        player->display_media = source->media.media;
        player->display_document = source->media.document;
        player->projection_requested = 0;
    }
    bool presented = player->slots[0].media.projection == player->stamp && source->media.projection == player->stamp;
    if (presented != player->displayed) {
        player->displayed = presented;
        player->frame_ready = presented && source->media.frame_ready;
        show_cover(player);
        if (presented && GetAncestor(GetFocus(), GA_ROOT) == player->window) SetFocus(player->window);
    } else if (presented && !player->frame_ready && source->media.frame_ready) {
        player->frame_ready = true;
        update_audio_gate(player);
    }
    ULONGLONG now = GetTickCount64();
    if (!presented && (!player->projection_requested || now - player->projection_requested >= 550)) {
        player->projection_requested = now;
        request_projection(player, source);
    }
}

static void show_media_state(Player *player, const MediaSlot *source)
{
    PlayerUi *ui = &player->ui;
    ui->has_media = source != NULL;
    if (!source) return;
    const MediaSample *media = &source->media;
    if (GetTickCount64() >= player->control_hold) {
        ui->paused = media->paused;
        ui->muted = media->muted;
        ui->elapsed = media->position;
        ui->volume = media->volume;
    }
    ui->duration = media->duration;
    ui->buffered = media->buffered;
    if (ui->pressed == PLAYER_TIMELINE) ui->elapsed = player->slider_value * ui->duration;
    if (ui->pressed == PLAYER_VOLUME) {
        ui->volume = player->slider_value;
        ui->muted = player->slider_value <= 0;
    }
}

static void poll_player(Player *player)
{
    if (!player->ready) return;
    if (player->series_page) {
        if (!player->ui.page) {
            if (GetTickCount64() - player->route_started >= 10000) show_series_page(player);
            else if (player->slots[0].observer_ready) poll_episodes(player);
            else collect_sample(player, 0);
        }
        return;
    }
    LPWSTR address = NULL;
    wchar_t route[2049] = L"";
    if (SUCCEEDED(ICoreWebView2_get_Source(player->view, &address)) &&
        browser_episode(address, NULL, route) && !same_series(route, player->url)) *route = 0;
    CoTaskMemFree(address);
    reset_route(player, route, false);
    if (!*route) return;
    poll_episodes(player);

    MediaSlot *current = active_media(player);
    update_projection(player, current);
    show_media_state(player, current);
    if (!player->last_write && !current && !player->waiting_feedback && GetTickCount64() - player->route_started >= 12000) {
        player->waiting_feedback = true;
        set_status(player, L"这条线路暂未提供可播放的视频");
    } else if (current && (player->waiting_feedback || (!player->last_write && current->media.wait_for_click))) {
        player->waiting_feedback = false;
        set_status(player, current->media.wait_for_click ? L"请点击视频画面开始播放" : L"已连接视频 · 播放后自动保存进度");
    }
    if (player->seek_pending && current) {
        player->seek_pending = false;
        if (current->media.position < 4 && player->resume_position < current->media.duration - 2) {
            wchar_t seek[128], label[100];
            swprintf(seek, ARRAYSIZE(seek), L"globalThis.__anideskCPlaybackV1?.seek(%d,%d)",
                current->media.media, (int)player->resume_position);
            run_script(player, current, seek, NULL);
            int seconds = (int)player->resume_position;
            swprintf(label, ARRAYSIZE(label), L"继续观看 %02d:%02d", seconds / 60, seconds % 60);
            set_status(player, label);
        }
    } else save_position(player, false);

    for (unsigned i = 0; i < ARRAYSIZE(player->slots); ++i) {
        MediaSlot *slot = &player->slots[i];
        if (i && !slot->frame) continue;
        if (slot->frame) {
            int destroyed = 0;
            if (FAILED(ICoreWebView2Frame2_IsDestroyed(slot->frame, &destroyed)) || destroyed) {
                release_slot(slot);
                continue;
            }
        }
        collect_sample(player, i);
    }
    repaint_transport(player);
}

static void add_frame(Player *player, unsigned parent, unsigned parent_serial, ICoreWebView2FrameCreatedEventArgs *args)
{
    if (!player->window || player->slots[parent].serial != parent_serial) return;
    unsigned index;
    for (index = 1; index < ARRAYSIZE(player->slots); ++index) {
        if (!player->slots[index].frame) break;
    }
    if (index >= ARRAYSIZE(player->slots)) return;
    ICoreWebView2Frame *object = NULL;
    if (FAILED(ICoreWebView2FrameCreatedEventArgs_get_Frame(args, &object))) return;
    MediaSlot *slot = &player->slots[index];
    if (SUCCEEDED(ICoreWebView2Frame_QueryInterface(object, &iid_frame2, (void **)&slot->frame))) {
        slot->serial = ++player->next_slot;
        slot->parent = parent;
        slot->parent_serial = parent_serial;
        if (SUCCEEDED(ICoreWebView2Frame_QueryInterface(object, &iid_frame7, (void **)&slot->children))) {
            ICoreWebView2FrameChildFrameCreatedEventHandler *handler = child_frame_make(player, index);
            if (handler) {
                slot->child_hook = SUCCEEDED(ICoreWebView2Frame7_add_FrameCreated(slot->children, handler, &slot->child_token));
                ICoreWebView2FrameChildFrameCreatedEventHandler_Release(handler);
            }
        }
    }
    ICoreWebView2Frame_Release(object);
}

static HRESULT child_frame_call(child_frameHandler *handler, ICoreWebView2Frame *sender, ICoreWebView2FrameCreatedEventArgs *args)
{
    (void)sender;
    add_frame(handler->player, handler->slot, handler->serial, args);
    return S_OK;
}

static HRESULT frame_call(frameHandler *handler, ICoreWebView2 *sender, ICoreWebView2FrameCreatedEventArgs *args)
{
    (void)sender;
    add_frame(handler->player, 0, 0, args);
    return S_OK;
}

static HRESULT nav_start_call(nav_startHandler *handler, ICoreWebView2 *view, ICoreWebView2NavigationStartingEventArgs *args)
{
    (void)view;
    Player *player = handler->player;
    LPWSTR address = NULL;
    wchar_t route[2049] = L"";
    bool obtained = player->window && SUCCEEDED(ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &address)) && address;
    bool detail = obtained && player->series_entry && age_detail_id(address, NULL) && same_series(address, player->url);
    bool valid = detail || (obtained && browser_episode(address, NULL, route) && same_series(route, player->url));
    CoTaskMemFree(address);
    if (valid) {
        ICoreWebView2NavigationStartingEventArgs_get_NavigationId(args, &player->navigation);
        player->ready = false;
        if (player->series_page && !detail) player->ui.page = false;
        player->series_page = detail;
        reset_route(player, route, true);
        if (detail && !player->ui.page) set_status(player, L"正在读取 AGE 的可用集数…");
        if (!detail && player->series_entry && !player->opened_episode) {
            player->resume_position = browser_resume_position(player->database, player->id, route);
            player->seek_pending = player->resume_position >= 1;
        }
        show_cover(player);
    } else {
        ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        if (player->window) set_status(player, L"当前窗口只播放这部作品。可用浏览器打开原地址。");
    }
    return S_OK;
}

static HRESULT nav_done_call(nav_doneHandler *handler, ICoreWebView2 *view, ICoreWebView2NavigationCompletedEventArgs *args)
{
    (void)view;
    Player *player = handler->player;
    UINT64 navigation = 0;
    if (!player->window || FAILED(ICoreWebView2NavigationCompletedEventArgs_get_NavigationId(args, &navigation)) ||
        player->navigation != navigation) return S_OK;
    BOOL success = FALSE;
    ICoreWebView2NavigationCompletedEventArgs_get_IsSuccess(args, &success);
    player->ready = success != FALSE;
    if (!success) set_status(player, L"播放页载入失败，可改用浏览器打开。");
    else {
        if (!player->series_page) player->opened_episode = true;
        poll_player(player);
    }
    return S_OK;
}

static HRESULT popup_call(popupHandler *handler, ICoreWebView2 *view, ICoreWebView2NewWindowRequestedEventArgs *args)
{
    LPWSTR address = NULL;
    wchar_t route[2049];
    ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);
    if (handler->player->window && SUCCEEDED(ICoreWebView2NewWindowRequestedEventArgs_get_Uri(args, &address)) &&
        browser_episode(address, NULL, route) && same_series(route, handler->player->url))
        ICoreWebView2_Navigate(view, route);
    CoTaskMemFree(address);
    return S_OK;
}

static HRESULT permission_call(permissionHandler *handler, ICoreWebView2 *view, ICoreWebView2PermissionRequestedEventArgs *args)
{
    (void)handler; (void)view;
    COREWEBVIEW2_PERMISSION_KIND kind;
    if (FAILED(ICoreWebView2PermissionRequestedEventArgs_get_PermissionKind(args, &kind)) ||
        kind != COREWEBVIEW2_PERMISSION_KIND_AUTOPLAY)
        ICoreWebView2PermissionRequestedEventArgs_put_State(args, COREWEBVIEW2_PERMISSION_STATE_DENY);
    return S_OK;
}

static HRESULT download_call(downloadHandler *handler, ICoreWebView2 *view, ICoreWebView2DownloadStartingEventArgs *args)
{
    (void)handler; (void)view;
    ICoreWebView2DownloadStartingEventArgs_put_Cancel(args, TRUE);
    return S_OK;
}

static HRESULT shortcut_call(shortcutHandler *handler, ICoreWebView2Controller *controller,
                             ICoreWebView2AcceleratorKeyPressedEventArgs *args)
{
    (void)controller;
    COREWEBVIEW2_KEY_EVENT_KIND kind;
    UINT key;
    Player *player = handler->player;
    if (!player->window || FAILED(ICoreWebView2AcceleratorKeyPressedEventArgs_get_KeyEventKind(args, &kind)) ||
        kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN ||
        FAILED(ICoreWebView2AcceleratorKeyPressedEventArgs_get_VirtualKey(args, &key))) return S_OK;
    bool handled = key == VK_F11 || (key == VK_ESCAPE && player->ui.fullscreen);
    if (!player->ui.page && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) {
        if (player->ui.has_media)
            handled |= key == VK_SPACE || key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN ||
                key == VK_MEDIA_PLAY_PAUSE || key == 'F' || key == 'M';
        if (player->ui.episode_count > 1) handled |= key == 'P' || key == 'N';
    }
    if (handled) {
        ICoreWebView2AcceleratorKeyPressedEventArgs_put_Handled(args, TRUE);
        PostMessageW(player->window, PLAYER_SHORTCUT, key, 0);
    }
    return S_OK;
}

static void configure_view(Player *player)
{
    ICoreWebView2Settings *settings = NULL;
    if (SUCCEEDED(ICoreWebView2_get_Settings(player->view, &settings))) {
        ICoreWebView2Settings_put_AreHostObjectsAllowed(settings, FALSE);
        ICoreWebView2Settings_put_IsWebMessageEnabled(settings, FALSE);
        ICoreWebView2Settings_put_AreDevToolsEnabled(settings, FALSE);
        ICoreWebView2Settings_put_IsStatusBarEnabled(settings, FALSE);
        ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(settings, FALSE);
        ICoreWebView2Settings_Release(settings);
    }
    ICoreWebView2NavigationStartingEventHandler *starting = nav_start_make(player, 0);
    ICoreWebView2NavigationCompletedEventHandler *done = nav_done_make(player, 0);
    ICoreWebView2NewWindowRequestedEventHandler *new_window = popup_make(player, 0);
    ICoreWebView2PermissionRequestedEventHandler *request = permission_make(player, 0);
    if (starting) {
        player->start_hook = SUCCEEDED(ICoreWebView2_add_NavigationStarting(player->view, starting, &player->start_token));
        ICoreWebView2NavigationStartingEventHandler_Release(starting);
    }
    if (done) {
        player->finish_hook = SUCCEEDED(ICoreWebView2_add_NavigationCompleted(player->view, done, &player->finish_token));
        ICoreWebView2NavigationCompletedEventHandler_Release(done);
    }
    if (new_window) {
        player->popup_hook = SUCCEEDED(ICoreWebView2_add_NewWindowRequested(player->view, new_window, &player->popup_token));
        ICoreWebView2NewWindowRequestedEventHandler_Release(new_window);
    }
    if (request) {
        player->permission_hook = SUCCEEDED(ICoreWebView2_add_PermissionRequested(player->view, request, &player->permission_token));
        ICoreWebView2PermissionRequestedEventHandler_Release(request);
    }
    if (SUCCEEDED(ICoreWebView2_QueryInterface(player->view, &iid_view4, (void **)&player->frames))) {
        ICoreWebView2FrameCreatedEventHandler *child = frame_make(player, 0);
        if (child) {
            player->frame_hook = SUCCEEDED(ICoreWebView2_4_add_FrameCreated(player->frames, child, &player->frame_token));
            ICoreWebView2FrameCreatedEventHandler_Release(child);
        }
        ICoreWebView2DownloadStartingEventHandler *file = download_make(player, 0);
        if (file) {
            player->download_hook = SUCCEEDED(ICoreWebView2_4_add_DownloadStarting(player->frames, file, &player->download_token));
            ICoreWebView2DownloadStartingEventHandler_Release(file);
        }
    }
    ICoreWebView2AcceleratorKeyPressedEventHandler *keys = shortcut_make(player, 0);
    if (keys) {
        player->key_hook = SUCCEEDED(ICoreWebView2Controller_add_AcceleratorKeyPressed(player->controller, keys, &player->key_token));
        ICoreWebView2AcceleratorKeyPressedEventHandler_Release(keys);
    }
}

static HRESULT controller_call(controllerHandler *handler, HRESULT result, ICoreWebView2Controller *control)
{
    Player *player = handler->player;
    if (!player->window) {
        if (control) ICoreWebView2Controller_Close(control);
        return S_OK;
    }
    if (FAILED(result) || !control || FAILED(ICoreWebView2Controller_get_CoreWebView2(control, &player->view))) {
        set_status(player, L"内置播放器无法启动，可用浏览器打开。");
        return S_OK;
    }
    player->controller = control;
    ICoreWebView2Controller_AddRef(control);
    ICoreWebView2_QueryInterface(player->view, &iid_view8, (void **)&player->audio);
    update_audio_gate(player);
    configure_view(player);
    if (!player->start_hook || !player->finish_hook || !player->popup_hook || !player->permission_hook || !player->download_hook) {
        set_status(player, L"无法初始化播放器，可改用浏览器打开。");
        return S_OK;
    }
    resize_player(player);
    ICoreWebView2Controller_put_IsVisible(control, TRUE);
    show_cover(player);
    player->ui.page_available = true;
    ICoreWebView2_Navigate(player->view, player->url);
    SetTimer(player->window, PLAYER_TIMER, 260, NULL);
    return S_OK;
}

static HRESULT environment_call(environmentHandler *handler, HRESULT result, ICoreWebView2Environment *env)
{
    Player *player = handler->player;
    if (!player->window) return S_OK;
    if (FAILED(result) || !env) {
        set_status(player, L"WebView2 启动失败，可用浏览器打开。");
        return S_OK;
    }
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *next = controller_make(player, 0);
    if (!next) return E_OUTOFMEMORY;
    HRESULT begun = ICoreWebView2Environment_CreateCoreWebView2Controller(env, player->window, next);
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler_Release(next);
    if (FAILED(begun)) set_status(player, L"无法创建播放窗口，可用浏览器打开。");
    return S_OK;
}

static void begin_player(Player *player)
{
    wchar_t directory[PORTABLE_PATH_LENGTH], path[PORTABLE_PATH_LENGTH], profile[PORTABLE_PATH_LENGTH];
    int size = swprintf(directory, ARRAYSIZE(directory), L"%ls\\player", player->directory);
    bool ok = player_directory(player->directory) && size > 0 && size < (int)ARRAYSIZE(directory) && player_directory(directory);
    if (ok) {
        int dll = swprintf(path, ARRAYSIZE(path), L"%ls\\WebView2Loader-3650.58.dll", directory);
        int data = swprintf(profile, ARRAYSIZE(profile), L"%ls\\profile", directory);
        ok = dll > 0 && dll < (int)ARRAYSIZE(path) && data > 0 && data < (int)ARRAYSIZE(profile) && player_directory(profile);
    }
    HMODULE loader = ok ? player_loader(path) : NULL;
    if (!loader || !player->script) { set_status(player, L"无法载入内置播放器组件，可用浏览器打开。"); return; }
    FARPROC create = GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions");
    FARPROC find = GetProcAddress(loader, "GetAvailableCoreWebView2BrowserVersionString");
    CreateEnvironment create_environment = NULL;
    FindBrowserVersion find_runtime = NULL;
    memcpy(&create_environment, &create, sizeof create_environment);
    memcpy(&find_runtime, &find, sizeof find_runtime);
    LPWSTR version = NULL;
    bool available = find_runtime && SUCCEEDED(find_runtime(NULL, &version)) && version;
    CoTaskMemFree(version);
    if (!available || !create_environment) {
        player->ui.runtime_needed = true;
        resize_player(player);
        set_status(player, L"此电脑需要 Microsoft WebView2 运行时。");
        return;
    }
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *handler = environment_make(player, 0);
    if (!handler) return;
    HRESULT started = create_environment(NULL, profile, NULL, handler);
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler_Release(handler);
    if (FAILED(started)) set_status(player, L"无法启动 WebView2，可用浏览器打开。");
}

static void release_view(Player *player)
{
    for (size_t i = 1; i < ARRAYSIZE(player->slots); ++i) release_slot(&player->slots[i]);
    if (player->audio) {
        ICoreWebView2_8_Release(player->audio);
        player->audio = NULL;
    }
    if (player->frames) {
        if (player->frame_hook) ICoreWebView2_4_remove_FrameCreated(player->frames, player->frame_token);
        if (player->download_hook) ICoreWebView2_4_remove_DownloadStarting(player->frames, player->download_token);
        ICoreWebView2_4_Release(player->frames);
        player->frames = NULL;
    }
    if (player->view) {
        if (player->start_hook) ICoreWebView2_remove_NavigationStarting(player->view, player->start_token);
        if (player->finish_hook) ICoreWebView2_remove_NavigationCompleted(player->view, player->finish_token);
        if (player->popup_hook) ICoreWebView2_remove_NewWindowRequested(player->view, player->popup_token);
        if (player->permission_hook) ICoreWebView2_remove_PermissionRequested(player->view, player->permission_token);
        ICoreWebView2_Release(player->view);
        player->view = NULL;
    }
    if (player->controller) {
        if (player->key_hook) ICoreWebView2Controller_remove_AcceleratorKeyPressed(player->controller, player->key_token);
        ICoreWebView2Controller_Close(player->controller);
        ICoreWebView2Controller_Release(player->controller);
        player->controller = NULL;
    }
}

static bool media_command(Player *player, const wchar_t *action, int value)
{
    MediaSlot *source = active_media(player);
    if (!player->view || !source) return false;
    wchar_t code[145];
    swprintf(code, ARRAYSIZE(code), L"globalThis.__anideskCPlaybackV1?.command(%d,'%ls',%d)",
        source->media.media, action, value);
    return SUCCEEDED(run_script(player, source, code, NULL));
}

static void seek_player(Player *player, double seconds)
{
    if (!player->ui.has_media) return;
    seconds = fmax(0, fmin(seconds, player->ui.duration));
    if (!media_command(player, L"seek", (int)lround(seconds))) return;
    player->ui.elapsed = seconds;
    player->control_hold = GetTickCount64() + 500;
}

static void set_volume(Player *player, double volume)
{
    if (!player->ui.has_media) return;
    volume = fmax(0, fmin(volume, 1));
    if (!media_command(player, L"volume", (int)lround(volume * 100))) return;
    player->ui.volume = volume;
    player->ui.muted = volume <= 0;
    player->control_hold = GetTickCount64() + 500;
}

static void toggle_fullscreen(Player *player)
{
    HWND window = player->window;
    if (player->ui.fullscreen) {
        player->ui.fullscreen = false;
        KillTimer(window, PLAYER_POINTER_TIMER);
        show_transport(player, false);
        SetWindowLongPtrW(window, GWL_STYLE, player->restored_style);
        SetWindowLongPtrW(window, GWL_EXSTYLE, player->restored_exstyle);
        SetWindowPlacement(window, &player->restored);
        SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    } else {
        if (!player->displayed || !player->transport) return;
        MONITORINFO monitor = {.cbSize = sizeof monitor};
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        player->restored.length = sizeof player->restored;
        if (!GetWindowPlacement(window, &player->restored)) return;
        player->restored_style = GetWindowLongPtrW(window, GWL_STYLE);
        player->restored_exstyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        player->ui.fullscreen = true;
        show_transport(player, false);
        player->ui.episodes_open = false;
        player->transport_until = 0;
        GetCursorPos(&player->fullscreen_pointer);
        RECT r = monitor.rcMonitor;
        SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowLongPtrW(window, GWL_EXSTYLE, player->restored_exstyle & ~(LONG_PTR)(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        SetTimer(window, PLAYER_POINTER_TIMER, 75, NULL);
    }
    player->ui.hover = player->ui.focus = PLAYER_NONE;
    resize_player(player);
}

static void toggle_episodes(Player *player, bool open)
{
    PlayerUi *ui = &player->ui;
    ui->episodes_open = open;
    if (open) {
        ui->episode_anchor = player_ui_adjacent(ui, -1) + 1;
        ui->episode_anchor = min(ui->episode_anchor, ui->episode_count - 1);
    }
    resize_player(player);
    if (open) ui->focus = (PlayerAction)(PLAYER_EPISODE_FIRST + ui->episode_anchor - ui->episode_start);
    else ui->focus = PLAYER_EPISODES;
}

static void change_episode_page(Player *player, int direction)
{
    PlayerUi *ui = &player->ui;
    PlayerAction action = direction < 0 ? PLAYER_EPISODES_BACK : PLAYER_EPISODES_FORWARD;
    if (!player_ui_enabled(ui, action)) return;
    ui->episode_anchor = ui->episode_start + direction * ui->episode_page_size;
    ui->focus = action;
    resize_player(player);
}

static void choose_episode(Player *player, int index)
{
    PlayerUi *ui = &player->ui;
    if (!player->view || index < 0 || index >= ui->episode_count) return;
    if (ui->episodes_open) toggle_episodes(player, false);
    const PlayerEpisode *episode = &ui->episodes[index];
    if (episode->number == ui->episode) return;
    const wchar_t *suffix = wcsrchr(player->route, L'/');
    wchar_t address[2049];
    if (!suffix) return;
    int length = swprintf(address, ARRAYSIZE(address), L"%.*ls%ls", (int)(suffix - player->route + 1), player->route, episode->suffix);
    if (length > 0 && length < (int)ARRAYSIZE(address) &&
        FAILED(ICoreWebView2_Navigate(player->view, address))) set_status(player, L"这集暂时无法打开");
}

static void invoke_player(Player *player, PlayerAction action)
{
    PlayerUi *ui = &player->ui;
    if (!player_ui_enabled(ui, action)) return;
    if (action >= PLAYER_EPISODE_FIRST) {
        choose_episode(player, ui->episode_start + (action - PLAYER_EPISODE_FIRST));
        return;
    }
    switch (action) {
    case PLAYER_BACK: DestroyWindow(player->window); return;
    case PLAYER_EPISODES: toggle_episodes(player, !ui->episodes_open); break;
    case PLAYER_EPISODES_BACK: change_episode_page(player, -1); break;
    case PLAYER_EPISODES_FORWARD: change_episode_page(player, 1); break;
    case PLAYER_PREVIOUS: choose_episode(player, player_ui_adjacent(ui, -1)); break;
    case PLAYER_NEXT: choose_episode(player, player_ui_adjacent(ui, 1)); break;
    case PLAYER_PAGE:
        ui->page = !ui->page;
        if (ui->page) clear_projection(player, true);
        else {
            if (player->series_page) {
                player->episode_checks = 0;
                player->route_started = GetTickCount64();
            }
            poll_player(player);
        }
        show_cover(player);
        set_status(player, ui->page ? L"原网页 · 可在页面选择线路或集数" : player->series_page ? L"正在读取 AGE 的可用集数…" : L"正在连接视频画面");
        break;
    case PLAYER_EXTERNAL:
        save_position(player, true);
        if (ui->has_media && !ui->paused) media_command(player, L"pause", 0);
        if ((INT_PTR)ShellExecuteW(player->window, L"open", *player->route ? player->route : player->url,
            NULL, NULL, SW_SHOWNORMAL) <= 32) set_status(player, L"无法打开浏览器");
        break;
    case PLAYER_RUNTIME:
        ShellExecuteW(player->window, L"open", runtime_site, NULL, NULL, SW_SHOWNORMAL);
        break;
    case PLAYER_PLAY:
        if (media_command(player, ui->paused ? L"play" : L"pause", 0)) {
            ui->paused = !ui->paused;
            player->control_hold = GetTickCount64() + 500;
        }
        break;
    case PLAYER_REWIND: seek_player(player, ui->elapsed - 10); break;
    case PLAYER_FORWARD: seek_player(player, ui->elapsed + 10); break;
    case PLAYER_MUTE:
        if (media_command(player, L"mute", 0)) {
            ui->muted = !ui->muted;
            if (!ui->muted && !ui->volume) ui->volume = .65;
            player->control_hold = GetTickCount64() + 500;
        }
        break;
    case PLAYER_FULLSCREEN: toggle_fullscreen(player); break;
    default: break;
    }
    repaint_player(player);
}

static void cycle_focus(Player *player)
{
    PlayerUi *ui = &player->ui;
    int direction = GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
    int action = ui->focus;
    for (unsigned i = 0; i < PLAYER_CONTROL_COUNT; ++i) {
        action = (action + PLAYER_CONTROL_COUNT + direction) % PLAYER_CONTROL_COUNT;
        if (player_ui_enabled(ui, (PlayerAction)action)) {
            ui->focus = (PlayerAction)action;
            break;
        }
    }
}

static bool player_key(Player *player, WPARAM key)
{
    PlayerUi *ui = &player->ui;
    switch (key) {
    case VK_TAB:
        if (ui->fullscreen) {
            player->transport_until = GetTickCount64() + 2100;
            show_transport(player, true);
        }
        cycle_focus(player);
        break;
    case VK_ESCAPE:
        if (ui->fullscreen) toggle_fullscreen(player);
        else if (ui->episodes_open) toggle_episodes(player, false);
        else if (ui->page) invoke_player(player, PLAYER_PAGE);
        else return false;
        break;
    case 'F': case VK_F11: invoke_player(player, PLAYER_FULLSCREEN); break;
    case 'M': invoke_player(player, PLAYER_MUTE); break;
    case 'P': invoke_player(player, PLAYER_PREVIOUS); break;
    case 'N': invoke_player(player, PLAYER_NEXT); break;
    case VK_PRIOR: case VK_NEXT:
        if (!ui->episodes_open) return false;
        change_episode_page(player, key == VK_PRIOR ? -1 : 1);
        break;
    case VK_LEFT:
        if (ui->focus == PLAYER_VOLUME) set_volume(player, ui->volume - .05);
        else seek_player(player, ui->elapsed - 10);
        break;
    case VK_RIGHT:
        if (ui->focus == PLAYER_VOLUME) set_volume(player, ui->volume + .05);
        else seek_player(player, ui->elapsed + 10);
        break;
    case VK_UP: set_volume(player, ui->volume + .05); break;
    case VK_DOWN: set_volume(player, ui->volume - .05); break;
    case VK_RETURN:
        if (ui->focus == PLAYER_TIMELINE || ui->focus == PLAYER_VOLUME) return true;
        invoke_player(player, ui->focus ? ui->focus : PLAYER_PLAY);
        return true;
    case VK_SPACE: case VK_MEDIA_PLAY_PAUSE: invoke_player(player, PLAYER_PLAY); break;
    default: return false;
    }
    repaint_player(player);
    return true;
}

static void pointer_position(Player *player, HWND source, LPARAM coords, float *x, float *y)
{
    POINT point = {GET_X_LPARAM(coords), GET_Y_LPARAM(coords)};
    if (source) MapWindowPoints(source, player->window, &point, 1);
    else ScreenToClient(player->window, &point);
    float scale = 96.f / (float)player_dpi(player->window);
    *x = point.x * scale;
    *y = point.y * scale;
}

static void move_slider(Player *player, float x)
{
    PlayerUi *ui = &player->ui;
    if (ui->pressed != PLAYER_TIMELINE && ui->pressed != PLAYER_VOLUME) return;
    player->slider_value = player_ui_ratio(ui->control[ui->pressed], x);
    if (ui->pressed == PLAYER_TIMELINE) ui->elapsed = player->slider_value * ui->duration;
    else {
        ui->volume = player->slider_value;
        ui->muted = ui->volume <= 0;
    }
}

static bool player_mouse(Player *player, HWND source, UINT message, WPARAM wparam, LPARAM lparam)
{
    PlayerUi *ui = &player->ui;
    float x, y;
    switch (message) {
    case WM_MOUSEMOVE: {
        pointer_position(player, source, lparam, &x, &y);
        PlayerAction previous = ui->hover;
        ui->hover = player_ui_hit(ui, x, y);
        SetCursor(LoadCursorW(NULL, ui->hover ? IDC_HAND : IDC_ARROW));
        TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, source, 0};
        TrackMouseEvent(&track);
        move_slider(player, x);
        if (previous != ui->hover || ui->pressed) InvalidateRect(source, NULL, FALSE);
        return true;
    }
    case WM_MOUSELEAVE:
        ui->hover = PLAYER_NONE;
        InvalidateRect(source, NULL, FALSE);
        return true;
    case WM_LBUTTONDOWN:
        SetFocus(player->window);
        pointer_position(player, source, lparam, &x, &y);
        ui->pressed = player_ui_hit(ui, x, y);
        ui->focus = ui->pressed;
        if (ui->pressed) SetCapture(source);
        move_slider(player, x);
        InvalidateRect(source, NULL, FALSE);
        return true;
    case WM_LBUTTONUP: {
        pointer_position(player, source, lparam, &x, &y);
        PlayerAction action = ui->pressed;
        move_slider(player, x);
        ui->pressed = PLAYER_NONE;
        if (GetCapture() == source) ReleaseCapture();
        InvalidateRect(source, NULL, FALSE);
        if (action == PLAYER_TIMELINE) seek_player(player, player->slider_value * ui->duration);
        else if (action == PLAYER_VOLUME) set_volume(player, player->slider_value);
        else if (action && action == player_ui_hit(ui, x, y)) invoke_player(player, action);
        return true;
    }
    case WM_MOUSEWHEEL:
        pointer_position(player, NULL, lparam, &x, &y);
        if (!ui->episodes_open || x < ui->episode_panel.left || x >= ui->episode_panel.right ||
            y < ui->episode_panel.top || y >= ui->episode_panel.bottom) return false;
        change_episode_page(player, GET_WHEEL_DELTA_WPARAM(wparam) < 0 ? 1 : -1);
        return true;
    case WM_CAPTURECHANGED:
        ui->pressed = PLAYER_NONE;
        InvalidateRect(source, NULL, FALSE);
        return true;
    }
    return false;
}

static void paint_player(Player *player)
{
    PAINTSTRUCT paint;
    BeginPaint(player->window, &paint);
    RECT bounds;
    GetClientRect(player->window, &bounds);
    UINT dpi = player_dpi(player->window);
    if (graphics_window(&player->graphics, player->window, (UINT)bounds.right, (UINT)bounds.bottom, dpi)) {
        graphics_begin(&player->graphics);
        player_ui_render(&player->ui, &player->graphics, bounds.right * 96.f / dpi, bounds.bottom * 96.f / dpi);
        if (!graphics_end(&player->graphics)) InvalidateRect(player->window, NULL, FALSE);
    }
    EndPaint(player->window, &paint);
}

static LRESULT CALLBACK cover_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((const CREATESTRUCTW *)lparam)->lpCreateParams);
        return TRUE;
    }
    Player *player = (Player *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT && player) {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        RECT r;
        GetClientRect(window, &r);
        HBRUSH brush = CreateSolidBrush(RGB(8, 11, 17));
        FillRect(dc, &r, brush);
        DeleteObject(brush);
        SetTextColor(dc, RGB(155, 169, 187));
        SetBkMode(dc, TRANSPARENT);
        HFONT font = CreateFontW(-MulDiv(17, (int)player_dpi(window), 96), 0, 0, 0, FW_NORMAL, FALSE,
            FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH, L"Microsoft YaHei UI");
        HGDIOBJ previous = font ? SelectObject(dc, font) : NULL;
        r.left += 20; r.right -= 20;
        DrawTextW(dc, player->ui.status, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (font) { SelectObject(dc, previous); DeleteObject(font); }
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static LRESULT CALLBACK transport_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((const CREATESTRUCTW *)lparam)->lpCreateParams);
        return TRUE;
    }
    Player *player = (Player *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT && player && player->window) {
        PAINTSTRUCT paint;
        BeginPaint(window, &paint);
        RECT bounds;
        GetClientRect(window, &bounds);
        Graphics *g = &player->transport_graphics;
        if (graphics_window(g, window, (UINT)bounds.right, (UINT)bounds.bottom, player_dpi(player->window))) {
            D2D1_MATRIX_3X2_F shift = {._11 = 1, ._22 = 1, ._32 = -player->ui.transport.top};
            graphics_begin(g);
            ID2D1RenderTarget_SetTransform(g->target, &shift);
            player_ui_render_transport(&player->ui, g);
            shift._32 = 0;
            ID2D1RenderTarget_SetTransform(g->target, &shift);
            if (!graphics_end(g)) InvalidateRect(window, NULL, FALSE);
        }
        EndPaint(window, &paint);
        return 0;
    }
    if (player && player->window && player_mouse(player, window, message, wparam, lparam)) return 0;
    return DefWindowProcW(window, message, wparam, lparam);
}

static LRESULT CALLBACK player_window(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        Player *player = ((const CREATESTRUCTW *)lparam)->lpCreateParams;
        player->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)player_retain(player));
    }
    Player *player = (Player *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!player) return DefWindowProcW(window, message, wparam, lparam);
    if (player_mouse(player, window, message, wparam, lparam)) return 0;
    switch (message) {
    case WM_CREATE: {
        player->cover = CreateWindowExW(0, cover_class, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 0, 0,
            window, NULL, GetModuleHandleW(NULL), player);
        player->transport = CreateWindowExW(0, transport_class, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0,
            window, NULL, GetModuleHandleW(NULL), player);
        if (!player->cover || !player->transport) return -1;
        HMENU menu = GetSystemMenu(window, FALSE);
        if (menu) {
            InsertMenuW(menu, SC_CLOSE, MF_BYCOMMAND | MF_SEPARATOR, 0, NULL);
            InsertMenuW(menu, SC_CLOSE, MF_BYCOMMAND | MF_STRING, PLAYER_LICENSE, L"WebView2 许可证");
        }
        resize_player(player);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint_player(player); return 0;
    case WM_SIZE: resize_player(player); return 0;
    case WM_DPICHANGED: {
        const RECT *next = (const RECT *)lparam;
        SetWindowPos(window, NULL, next->left, next->top, next->right - next->left, next->bottom - next->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        resize_player(player);
        return 0;
    }
    case WM_MOVE:
        if (player->controller) ICoreWebView2Controller_NotifyParentWindowPositionChanged(player->controller);
        break;
    case WM_GETMINMAXINFO: {
        UINT dpi = player_dpi(window);
        MINMAXINFO *limits = (MINMAXINFO *)lparam;
        limits->ptMinTrackSize.x = MulDiv(500, (int)dpi, 96);
        limits->ptMinTrackSize.y = MulDiv(366, (int)dpi, 96);
        return 0;
    }
    case WM_TIMER:
        if (wparam == PLAYER_TIMER) poll_player(player);
        else if (wparam == PLAYER_POINTER_TIMER) poll_fullscreen_pointer(player);
        return 0;
    case WM_KEYDOWN:
        if (player_key(player, wparam)) return 0;
        break;
    case PLAYER_SHORTCUT:
        player_key(player, wparam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wparam & 0xfff0u) == PLAYER_LICENSE) {
            wchar_t *notice = resource_text(307);
            if (notice) { MessageBoxW(window, notice, L"Microsoft WebView2 SDK", MB_OK); free(notice); }
            return 0;
        }
        break;
    case WM_CLOSE: DestroyWindow(window); return 0;
    case WM_DESTROY:
        KillTimer(window, PLAYER_TIMER);
        KillTimer(window, PLAYER_POINTER_TIMER);
        save_position(player, true);
        player->window = NULL;
        player->cover = NULL;
        player->transport = NULL;
        release_view(player);
        return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        player_release(player);
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void player_close(HWND window)
{
    wchar_t type[32];
    if (window && GetClassNameW(window, type, ARRAYSIZE(type)) && wcscmp(type, player_class) == 0)
        DestroyWindow(window);
}

HWND player_open(HWND existing, HWND owner, UINT changed, Theme theme, const wchar_t *database,
                 const wchar_t *directory, const wchar_t *id, const wchar_t *title, const wchar_t *url, bool resume, int wanted)
{
    wchar_t canonical[2049];
    int episode = 0;
    bool detail = age_detail_id(url, NULL);
    if (!id || (!detail && !browser_episode(url, &episode, canonical))) return NULL;
    if (detail) wcscpy(canonical, url);
    Player *player = calloc(1, sizeof *player);
    if (!player) return NULL;
    player->references = 1;
    player->owner = owner;
    player->changed = changed;
    player->ui.theme = theme;
    player->ui.title = player->title;
    player->ui.paused = true;
    player->ui.episode = episode;
    player->series_entry = detail;
    player->requested_episode = detail && wanted > 0 && wanted <= 100000 ? wanted : 0;
    player->ui.episodes = player->episodes;
    swprintf(player->title, ARRAYSIZE(player->title), L"%.220ls", title ? title : L"播放");
    set_status(player, L"正在启动播放器…");
    player->database = _wcsdup(database);
    player->directory = _wcsdup(directory);
    player->id = _wcsdup(id);
    player->script = observer_script();
    wcscpy(player->url, canonical);
    HINSTANCE module = GetModuleHandleW(NULL);
    WNDCLASSEXW cls = {.cbSize = sizeof cls, .lpfnWndProc = player_window, .hInstance = module,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .hIcon = LoadIconW(module, MAKEINTRESOURCEW(100)),
        .lpszClassName = player_class};
    WNDCLASSEXW cover = {.cbSize = sizeof cover, .lpfnWndProc = cover_window, .hInstance = module,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = cover_class};
    WNDCLASSEXW transport = {.cbSize = sizeof transport, .lpfnWndProc = transport_window, .hInstance = module,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = transport_class};
    HWND window = NULL;
    if (player->database && player->directory && player->id && prepare_sample_reader(player) && graphics_init(&player->graphics, NULL) &&
        graphics_init(&player->transport_graphics, NULL) &&
        (RegisterClassExW(&cls) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) &&
        (RegisterClassExW(&cover) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) &&
        (RegisterClassExW(&transport) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS)) {
        wchar_t caption[256];
        swprintf(caption, ARRAYSIZE(caption), L"%.220ls · AniDesk 播放器", title ? title : L"播放");
        HWND parent = owner && IsWindowVisible(owner) && !IsIconic(owner) ? owner : NULL;
        int dpi = (int)(parent ? GetDpiForWindow(parent) : GetDpiForSystem());
        POINT cursor = {0};
        GetCursorPos(&cursor);
        HMONITOR target = parent ? MonitorFromWindow(parent, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO monitor = {.cbSize = sizeof monitor};
        RECT screen = {0};
        if (GetMonitorInfoW(target, &monitor)) screen = monitor.rcWork;
        else SystemParametersInfoW(SPI_GETWORKAREA, 0, &screen, 0);
        int width = min(MulDiv(1080, dpi, 96), screen.right - screen.left);
        int height = min(MulDiv(720, dpi, 96), screen.bottom - screen.top);
        window = CreateWindowExW(0, player_class, caption, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            screen.left + (screen.right - screen.left - width) / 2, screen.top + (screen.bottom - screen.top - height) / 2,
            width, height, parent, NULL, module, player);
        if (window) {
            player_close(existing);
            if (resume && !detail) player->resume_position = browser_resume_position(database, id, canonical);
            player->seek_pending = player->resume_position >= 1;
            ShowWindow(window, SW_SHOW);
            begin_player(player);
        }
    }
    player_release(player);
    return window;
}

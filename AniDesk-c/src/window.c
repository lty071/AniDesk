#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>

#include "following_page.h"
#include "age_source.h"
#include "backup.h"
#include "browser_bridge.h"
#include "catalog.h"
#include "library_dialogs.h"
#include "player.h"
#include "player_ui.h"
#include "reminder_window.h"
#include "storage.h"
#include "sync.h"

enum {
    APP_ICON = 100,
    TRAY_ICON = 1,
    DATE_TIMER = 1,
    SHOW_FOLLOWING = 103,
    EXIT_APP = 104,
    SHOW_REMINDER = 105,
    TOGGLE_REMINDER = 106,
    TRAY_EVENT = WM_APP + 1,
    SHOW_EXISTING = WM_APP + 2,
    JOB_DONE = WM_APP + 3,
    JOB_CATALOG_READY = WM_APP + 4,
    JOB_COVER_READY = WM_APP + 5,
    BROWSER_CHANGED = WM_APP + 6,
    AGE_DONE = WM_APP + 7,
    LIBRARY_INPUT = 350
};

static const wchar_t app_name[] = L"AniDesk C 版";

typedef enum { JOB_SYNC, JOB_IMPORT, JOB_EXPORT, JOB_CATALOG, JOB_COVER } JobOperation;

typedef struct {
    HWND window;
    JobOperation operation;
    BackupKind kind;
    wchar_t database[PORTABLE_PATH_LENGTH];
    wchar_t directory[PORTABLE_PATH_LENGTH];
    wchar_t file[PORTABLE_PATH_LENGTH];
    wchar_t message[200];
    int year;
    Quarter quarter;
    volatile LONG cancel;
} Job;

typedef struct AgeJob {
    struct AgeJob *next;
    HWND window;
    const wchar_t *database;
    wchar_t *id;
    volatile LONG cancel;
    AgeBindResult result;
} AgeJob;

typedef struct {
    HWND window;
    Graphics graphics;
    FollowingPage page;
    wchar_t data[32768];
    wchar_t database[32768];
    wchar_t preferences[32768];
    NOTIFYICONDATAW icon;
    bool in_tray;
    bool version_four;
    UINT taskbar_created;
    PageAction dragging;
    Job *job;
    HANDLE job_thread;
    AgeJob *age_job, *age_queue, *age_tail;
    HANDLE age_thread;
    bool exiting;
    bool catalog_started, catalog_due;
    wchar_t *sync_due;
    bool sync_everything;
    BrowserBridge *browser;
    HWND player;
    ReminderWindow *reminder;
    ReminderAppearance reminder_appearance;
    HWND fields[FIELD_COUNT];
    HFONT input_font;
    UINT input_dpi;
    HBRUSH input_color;
    Theme input_theme;
    bool updating_inputs, modal, deferred_reload;
    wchar_t job_status[200];
} App;

static bool portable_paths(App *app)
{
    DWORD length = GetModuleFileNameW(NULL, app->data, ARRAYSIZE(app->data));
    if (!length || length >= ARRAYSIZE(app->data)) return false;
    wchar_t *leaf = wcsrchr(app->data, L'\\');
    if (!leaf || (size_t)(leaf - app->data) + 24 >= ARRAYSIZE(app->data)) return false;
    wcscpy(leaf, L"\\data-c");
    swprintf(app->database, ARRAYSIZE(app->database), L"%ls\\anidesk.db", app->data);
    swprintf(app->preferences, ARRAYSIZE(app->preferences), L"%ls\\settings.ini", app->data);
    return true;
}

static Theme saved_theme(const App *app)
{
    wchar_t key[20];
    Theme theme = THEME_SODA;
    GetPrivateProfileStringW(L"appearance", L"theme", L"soda", key, ARRAYSIZE(key), app->preferences);
    parse_theme(key, &theme);
    return theme;
}

static void store_theme(App *app)
{
    if (app->page.sample) {
        app->page.saved_theme = app->page.theme;
        app->page.notice = L"已应用到本次样板预览";
    } else if ((CreateDirectoryW(app->data, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) &&
               WritePrivateProfileStringW(L"appearance", L"theme", theme_key(app->page.theme), app->preferences)) {
        app->page.saved_theme = app->page.theme;
        app->page.notice = L"已应用外观";
    } else {
        app->page.notice = L"外观设置保存失败，请检查 C 版数据目录";
    }
}

static void refresh_window(App *app)
{
    InvalidateRect(app->window, NULL, FALSE);
}

static void refresh_data(App *app, bool notice)
{
    reminder_window_refresh(app->reminder, false);
    if (app->modal) { app->deferred_reload = true; return; }
    graphics_drop_images(&app->graphics);
    page_reload(&app->page, app->database, notice);
    for (LibraryKind kind = LIBRARY_SEASON; kind < LIBRARY_COUNT; ++kind) {
        LibraryKind active;
        bool visible = page_library_kind(app->page.section, &active) && active == kind;
        if (app->page.library.panes[kind].loaded || visible)
            library_view_load(&app->page.library, app->database, kind, app->page.sample, true);
    }
    refresh_window(app);
}

static void sync_message(SyncReport report, wchar_t *message, size_t capacity)
{
    if (report.cancelled) {
        wcsncpy(message, L"同步已结束，已提交的日程已保留", capacity - 1);
    } else if (report.storage_error) {
        wcsncpy(message, L"无法打开 C 版数据副本", capacity - 1);
    } else {
        swprintf(message, capacity, L"AniList 更新 %u 部 · %u 部未匹配 · %u 部失败%ls · 备用源刷新 %u，缓存 %u",
                 report.updated, report.unmatched, report.failed, report.limited ? L"（限流，保留缓存）" : L"",
                 report.refreshed_sources, report.cached_sources);
    }
}

typedef struct {
    Job *job;
    const LibraryItems *items;
    volatile LONG index, covers;
} CoverBatch;

static DWORD WINAPI cache_covers(void *argument)
{
    CoverBatch *batch = argument;
    Job *job = batch->job;
    Catalog catalog;
    catalog_open(&catalog, &job->cancel);
    while (!http_cancelled(&job->cancel)) {
        size_t index = (size_t)InterlockedIncrement(&batch->index);
        if (index >= batch->items->count) break;
        const LibraryItem *item = &batch->items->items[index];
        if (catalog_cover(&catalog, job->directory, item->cover_url, item->cover_key)) {
            if (InterlockedIncrement(&batch->covers) % 6 == 1) PostMessageW(job->window, JOB_COVER_READY, 0, 0);
        }
    }
    catalog_close(&catalog);
    return 0;
}

static void refresh_catalog(Job *job)
{
    Catalog catalog;
    LibraryItems items = {0};
    catalog_open(&catalog, &job->cancel);
    bool fetched = catalog_season(&catalog, job->year, job->quarter, &items);
    catalog_close(&catalog);
    if (fetched && !http_cancelled(&job->cancel) && library_cache_subjects(job->database, &items)) {
        swprintf(job->message, ARRAYSIZE(job->message), L"%d 年%ls目录已更新 · Bangumi 返回 %zu 部作品",
                 job->year, quarter_label(job->quarter), items.count);
        PostMessageW(job->window, JOB_CATALOG_READY, 0, 0);
        CoverBatch batch = {.job = job, .items = &items, .index = -1};
        HANDLE workers[4];
        DWORD count = 0;
        for (size_t i = 0; i < ARRAYSIZE(workers) && i < items.count; ++i) {
            HANDLE thread = CreateThread(NULL, 0, cache_covers, &batch, 0, NULL);
            if (thread) workers[count++] = thread;
        }
        if (count) {
            WaitForMultipleObjects(count, workers, TRUE, INFINITE);
            for (DWORD i = 0; i < count; ++i) CloseHandle(workers[i]);
        } else cache_covers(&batch);
    } else wcscpy(job->message, fetched ? L"目录未更新，继续使用本地缓存" : L"Bangumi 目录刷新失败，继续显示本地缓存");
    library_free_items(&items);
}

static DWORD WINAPI run_job(void *argument)
{
    Job *job = argument;
    if (job->operation == JOB_SYNC) {
        sync_message(sync_schedule_for(job->database, *job->file ? job->file : NULL, NULL, NULL, &job->cancel),
                     job->message, ARRAYSIZE(job->message));
    } else if (job->operation == JOB_CATALOG) refresh_catalog(job);
    else if (job->operation == JOB_COVER) {
        Catalog catalog;
        wchar_t key[72] = L"";
        char *url = storage_utf8(job->file);
        storage_cover_name(url, key);
        free(url);
        catalog_open(&catalog, &job->cancel);
        catalog_cover(&catalog, job->directory, job->file, key);
        catalog_close(&catalog);
        wcscpy(job->message, L"作品已添加到 C 版");
    } else {
        BackupResult result;
        if (job->operation == JOB_IMPORT) backup_import(job->database, job->directory, job->file, &result);
        else backup_export(job->database, job->file, job->kind, &result);
        wcsncpy(job->message, result.message, ARRAYSIZE(job->message) - 1);
    }
    PostMessageW(job->window, JOB_DONE, 0, 0);
    return 0;
}

static bool start_job(App *app, JobOperation operation, BackupKind kind, const wchar_t *path)
{
    if (app->job || app->page.sample) return false;
    Job *job = calloc(1, sizeof *job);
    if (!job) { app->page.notice = L"无法启动操作"; return false; }
    job->window = app->window;
    job->operation = operation;
    job->kind = kind;
    wcscpy(job->database, app->database);
    wcscpy(job->directory, app->data);
    if (path) wcsncpy(job->file, path, ARRAYSIZE(job->file) - 1);
    job->year = app->page.library.year;
    job->quarter = app->page.library.quarter;
    app->job = job;
    app->job_thread = CreateThread(NULL, 0, run_job, job, 0, NULL);
    if (!app->job_thread) {
        app->job = NULL;
        free(job);
        app->page.notice = L"无法启动后台操作";
        return false;
    }
    app->page.busy = operation != JOB_CATALOG && operation != JOB_COVER;
    app->page.notice = operation == JOB_SYNC ? L"正在后台同步日程，现有记录仍可查看" :
                       operation == JOB_IMPORT ? L"正在校验并导入备份" :
                       operation == JOB_EXPORT ? L"正在导出备份" :
                       operation == JOB_CATALOG ? L"正在刷新 Bangumi 季度目录" : L"作品已添加，正在缓存封面";
    return true;
}

static void queue_catalog(App *app)
{
    if (app->page.sample) return;
    if (!app->job) {
        app->catalog_due = false;
        app->catalog_started = start_job(app, JOB_CATALOG, BACKUP_FOLLOWING, NULL);
    } else if (app->job->operation != JOB_CATALOG || app->job->year != app->page.library.year ||
               app->job->quarter != app->page.library.quarter) {
        app->catalog_due = true;
        if (app->job->operation == JOB_CATALOG) InterlockedExchange(&app->job->cancel, 1);
        app->page.notice = L"已切换季度，先显示本地缓存";
    }
}

static void queue_work_sync(App *app, const wchar_t *id)
{
    if (start_job(app, JOB_SYNC, BACKUP_FOLLOWING, id)) return;
    if (app->job && !app->sync_due && !app->sync_everything) app->sync_due = _wcsdup(id);
    else if (app->job) app->sync_everything = true;
}

static void free_age_job(AgeJob *job)
{
    free(job->id);
    free(job);
}

static DWORD WINAPI run_age_job(void *argument)
{
    AgeJob *job = argument;
    job->result = age_bind_following(job->database, job->id, NULL, NULL, &job->cancel);
    PostMessageW(job->window, AGE_DONE, 0, 0);
    return 0;
}

static void start_age_job(App *app)
{
    while (!app->exiting && !app->age_job && app->age_queue) {
        AgeJob *job = app->age_queue;
        app->age_queue = job->next;
        if (!app->age_queue) app->age_tail = NULL;
        app->age_thread = CreateThread(NULL, 0, run_age_job, job, 0, NULL);
        if (app->age_thread) app->age_job = job;
        else {
            free_age_job(job);
            app->page.notice = L"暂时无法启动 AGE 地址查找";
        }
    }
}

static void queue_age_binding(App *app, const wchar_t *id)
{
    if (app->page.sample || app->exiting || !id) return;
    if (app->age_job && wcscmp(app->age_job->id, id) == 0 && !http_cancelled(&app->age_job->cancel)) return;
    for (AgeJob *item = app->age_queue; item; item = item->next) {
        if (wcscmp(item->id, id) == 0) return;
    }
    AgeJob *job = calloc(1, sizeof *job);
    if (!job) { app->page.notice = L"暂时无法启动 AGE 地址查找"; return; }
    job->id = _wcsdup(id);
    if (!job->id) { free_age_job(job); app->page.notice = L"暂时无法启动 AGE 地址查找"; return; }
    job->window = app->window;
    job->database = app->database;
    if (app->age_tail) app->age_tail->next = job;
    else app->age_queue = job;
    app->age_tail = job;
    app->page.notice = L"正在后台匹配 AGE 播放地址";
    start_age_job(app);
}

static void cancel_age_binding(App *app, const wchar_t *id)
{
    if (app->age_job && wcscmp(app->age_job->id, id) == 0) InterlockedExchange(&app->age_job->cancel, 1);
    AgeJob *previous = NULL;
    for (AgeJob *job = app->age_queue; job; job = job->next) {
        if (wcscmp(job->id, id) != 0) {
            previous = job;
            continue;
        }
        if (previous) previous->next = job->next;
        else app->age_queue = job->next;
        if (app->age_tail == job) app->age_tail = previous;
        free_age_job(job);
        break;
    }
}

static void finish_age_job(App *app)
{
    if (!app->age_job) return;
    WaitForSingleObject(app->age_thread, INFINITE);
    CloseHandle(app->age_thread);
    app->age_thread = NULL;
    AgeBindResult result = http_cancelled(&app->age_job->cancel) ? AGE_CANCELLED : app->age_job->result;
    free_age_job(app->age_job);
    app->age_job = NULL;
    if (app->exiting) {
        if (!app->job) DestroyWindow(app->window);
        return;
    }
    switch (result) {
    case AGE_BOUND: app->page.notice = L"已绑定 AGE 默认播放地址"; refresh_data(app, false); break;
    case AGE_ALREADY_CONFIGURED: app->page.notice = L"正在使用已保存的播放地址"; break;
    case AGE_NOT_FOUND: app->page.notice = L"AGE 暂未找到可确认的作品，可在播放地址管理中重试"; break;
    case AGE_AMBIGUOUS: app->page.notice = L"AGE 有多个同名结果，可在播放地址管理中手动选择地址"; break;
    case AGE_UNAVAILABLE: app->page.notice = L"暂时无法连接 AGE，可在播放地址管理中重试"; break;
    case AGE_STORAGE_ERROR: app->page.notice = L"暂时无法保存 AGE 播放地址"; break;
    default: break;
    }
    start_age_job(app);
    refresh_window(app);
}

static void finish_job(App *app)
{
    if (!app->job) return;
    WaitForSingleObject(app->job_thread, INFINITE);
    CloseHandle(app->job_thread);
    app->job_thread = NULL;
    bool stale_catalog = app->job->operation == JOB_CATALOG &&
        (app->job->year != app->page.library.year || app->job->quarter != app->page.library.quarter);
    wcscpy(app->job_status, app->job->message);
    free(app->job);
    app->job = NULL;
    app->page.busy = false;
    if (app->exiting) { if (!app->age_job) DestroyWindow(app->window); return; }
    app->page.notice = stale_catalog ? NULL : app->job_status;
    refresh_data(app, false);
    if (app->sync_due || app->sync_everything) {
        start_job(app, JOB_SYNC, BACKUP_FOLLOWING, app->sync_everything ? NULL : app->sync_due);
        free(app->sync_due);
        app->sync_due = NULL;
        app->sync_everything = false;
    } else if (app->catalog_due) queue_catalog(app);
}

static void request_exit(App *app)
{
    app->exiting = true;
    reminder_window_enable(app->reminder, false);
    if (!app->job && !app->age_job) { DestroyWindow(app->window); return; }
    if (app->job) InterlockedExchange(&app->job->cancel, 1);
    if (app->age_job) InterlockedExchange(&app->age_job->cancel, 1);
    app->page.notice = L"正在结束后台操作";
    refresh_window(app);
}

static void choose_backup(App *app, bool importing, BackupKind kind)
{
    if (app->page.sample) return;
    if (app->job) {
        app->page.notice = L"后台任务正在进行，完成后即可处理备份";
        return;
    }
    wchar_t path[PORTABLE_PATH_LENGTH] = {0};
    if (!importing) {
        static const wchar_t *const names[] = {L"following", L"backlog", L"archive"};
        SYSTEMTIME now;
        GetLocalTime(&now);
        swprintf(path, ARRAYSIZE(path), L"AniDesk-C-%ls-%04u%02u%02u.anibackup", names[kind],
                 (unsigned)now.wYear, (unsigned)now.wMonth, (unsigned)now.wDay);
    }
    OPENFILENAMEW dialog = { .lStructSize = sizeof dialog, .hwndOwner = app->window,
        .lpstrFilter = L"AniDesk 备份 (*.anibackup)\0*.anibackup\0", .lpstrFile = path,
        .nMaxFile = ARRAYSIZE(path), .lpstrDefExt = L"anibackup",
        .lpstrTitle = importing ? L"导入到 C 版数据副本" : L"导出 C 版轻量备份",
        .Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (importing ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT) };
    BOOL selected = importing ? GetOpenFileNameW(&dialog) : GetSaveFileNameW(&dialog);
    if (selected) start_job(app, importing ? JOB_IMPORT : JOB_EXPORT, kind, path);
}

static void show_window(App *app)
{
    refresh_data(app, false);
    ShowWindow(app->window, IsIconic(app->window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(app->window);
    SetFocus(app->window);
}

static void add_icon(App *app)
{
    app->in_tray = Shell_NotifyIconW(NIM_ADD, &app->icon) != FALSE;
    app->version_four = false;
    if (app->in_tray) {
        app->icon.uVersion = NOTIFYICON_VERSION_4;
        app->version_four = Shell_NotifyIconW(NIM_SETVERSION, &app->icon) != FALSE;
    }
}

static void show_reminder(App *app)
{
    if (app->reminder) reminder_window_show(app->reminder);
    else {
        app->page.notice = L"桌面悬浮窗无法启动";
        refresh_window(app);
    }
}

static void toggle_reminder(App *app)
{
    bool enabled = !app->page.reminder_enabled;
    bool saved = app->page.sample || ((CreateDirectoryW(app->data, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) &&
        WritePrivateProfileStringW(L"overlay", L"enabled", enabled ? L"1" : L"0", app->preferences));
    if (!saved) {
        app->page.notice = L"悬浮窗设置保存失败";
    } else {
        app->page.reminder_enabled = enabled;
        reminder_window_enable(app->reminder, enabled);
        app->page.notice = enabled ? L"悬浮窗已开启，可从屏幕边缘或托盘展开" : L"桌面悬浮窗已关闭";
    }
    refresh_window(app);
}

static void tray_menu(App *app, WPARAM anchor)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, SHOW_FOLLOWING, L"显示 AniDesk C 版");
    AppendMenuW(menu, MF_STRING | (app->reminder && app->page.reminder_enabled ? 0 : MF_GRAYED),
        SHOW_REMINDER, L"显示追更悬浮窗");
    AppendMenuW(menu, MF_STRING | (app->page.reminder_enabled ? MF_CHECKED : 0), TOGGLE_REMINDER, L"启用追更悬浮窗");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, EXIT_APP, L"退出 C 版");
    SetMenuDefaultItem(menu, SHOW_FOLLOWING, FALSE);
    POINT point = {GET_X_LPARAM(anchor), GET_Y_LPARAM(anchor)};
    if (!anchor || (point.x == -1 && point.y == -1)) GetCursorPos(&point);
    SetForegroundWindow(app->window);
    UINT action = TrackPopupMenu(menu, TPM_NONOTIFY | TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                 point.x, point.y, 0, app->window, NULL);
    PostMessageW(app->window, WM_NULL, 0, 0);
    Shell_NotifyIconW(NIM_SETFOCUS, &app->icon);
    DestroyMenu(menu);
    if (action == SHOW_FOLLOWING) show_window(app);
    if (action == SHOW_REMINDER) show_reminder(app);
    if (action == TOGGLE_REMINDER) toggle_reminder(app);
    if (action == EXIT_APP) request_exit(app);
}

typedef enum { PLAY_DEFAULT, PLAY_BROWSER, PLAY_EXTENSION } PlaybackMode;

static bool open_address(App *app, const wchar_t *id, const wchar_t *title, const wchar_t *url,
                         PlaybackMode mode, bool resume, int episode)
{
    if (!http_playback_url(url)) {
        app->page.notice = L"播放地址无效，请检查 HTTP/HTTPS 地址";
        return false;
    }
    wchar_t canonical[2049], launch[128];
    bool tracked = !app->page.sample && id && browser_episode(url, NULL, canonical);
    bool automatic = mode == PLAY_DEFAULT && !app->page.sample && age_automatic_address(app->database, id, url);
    if (mode == PLAY_DEFAULT && (tracked || automatic)) {
        HWND window = player_open(app->player, app->window, BROWSER_CHANGED, app->page.theme,
            app->database, app->data, id, title, automatic ? url : canonical, resume || automatic, automatic ? episode : 0);
        if (window) { app->player = window; return true; }
        app->page.notice = L"内置播放器暂不可用，已尝试在浏览器中打开";
    } else if (tracked && mode == PLAY_EXTENSION) {
        if (!app->browser) app->browser = browser_start(app->database, app->data, app->window, BROWSER_CHANGED);
        if (!app->browser || !browser_launch(app->browser, id, canonical, launch)) {
            app->page.notice = L"C 版浏览器连接未启动，可使用「直接打开地址」";
            return false;
        }
        url = launch;
    }
    if ((INT_PTR)ShellExecuteW(app->window, L"open", url, NULL, NULL, SW_SHOWNORMAL) <= 32) {
        app->page.notice = L"无法打开播放地址，请检查默认浏览器设置";
        return false;
    }
    return true;
}

static bool open_reminder_address(void *context, const FollowedWork *work, const wchar_t *url, int episode)
{
    App *app = context;
    return !app->exiting && open_address(app, work->id, work->title, url, PLAY_DEFAULT, true, episode);
}

static void open_playback(App *app, bool resume)
{
    const FollowedWork *work = page_selected_work(&app->page);
    if (!work) return;
    const wchar_t *url = resume ? work->resume_url : app->page.link < work->link_count ? work->links[app->page.link].url : NULL;
    if (!url) return;
    int episode = app->page.airing < app->page.following.airing_count ? app->page.following.airings[app->page.airing].episode : 0;
    open_address(app, work->id, work->title, url, PLAY_DEFAULT, resume, episode);
}

static void select_view(FollowingPage *page, bool list)
{
    if (page->show_list != list) {
        page->show_list = list;
        page->scroll_y = 0;
    }
    page->link_menu = false;
}

static void show_section(App *app, PageSection section)
{
    app->page.section = section;
    app->page.link_menu = false;
    app->page.focus = -1;
    LibraryKind kind;
    if (!page_library_kind(section, &kind)) return;
    if (!app->page.library.panes[kind].loaded)
        library_view_load(&app->page.library, app->database, kind, app->page.sample, false);
    if (section == PAGE_SEASON && !app->catalog_started) queue_catalog(app);
}

static bool ask(App *app, const wchar_t *title, const wchar_t *message)
{
    return MessageBoxW(app->window, message, title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

static void end_modal(App *app)
{
    app->modal = false;
    if (app->deferred_reload) {
        app->deferred_reload = false;
        refresh_data(app, false);
    }
}

static void customize_reminder(App *app)
{
    ReminderAppearance edited = app->reminder_appearance;
    reminder_window_enable(app->reminder, false);
    app->modal = true;
    bool accepted = reminder_appearance_dialog(app->window, app->page.theme, &edited);
    end_modal(app);
    if (app->exiting) return;
    if (accepted) {
        bool saved = app->page.sample || ((CreateDirectoryW(app->data, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) &&
            reminder_appearance_save(app->preferences, edited));
        if (saved) {
            app->reminder_appearance = edited;
            reminder_window_apply(app->reminder, edited);
            app->page.notice = L"悬浮窗外观已应用";
        } else app->page.notice = L"悬浮窗外观保存失败";
    }
    reminder_window_enable(app->reminder, app->page.reminder_enabled);
}

static void change_quarter(App *app, int year, Quarter quarter)
{
    LibraryView *view = &app->page.library;
    if (year == view->year && quarter == view->quarter) return;
    view->year = year;
    view->quarter = quarter;
    library_view_empty_season(view);
    library_view_load(view, app->database, LIBRARY_SEASON, app->page.sample, false);
    queue_catalog(app);
    refresh_window(app);
}

static void commit_year(App *app)
{
    LibraryView *view = &app->page.library;
    wchar_t *end;
    long entered = wcstol(view->year_text, &end, 10);
    if (*view->year_text && !*end && entered >= 1960 && entered <= 2100)
        change_quarter(app, (int)entered, view->quarter);
    else swprintf(view->year_text, ARRAYSIZE(view->year_text), L"%d", view->year);
}

static UINT choose_menu(App *app, const wchar_t *const labels[], size_t size)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;
    for (size_t i = 0; i < size; ++i) AppendMenuW(menu, MF_STRING, i + 1, labels[i]);
    POINT at;
    GetCursorPos(&at);
    if (app->page.focus >= 0 && (size_t)app->page.focus < app->page.hit_count) {
        Rect area = app->page.hits[app->page.focus].area;
        float scale = (float)GetDpiForWindow(app->window) / 96;
        at = (POINT){(LONG)(area.left * scale), (LONG)(area.bottom * scale)};
        ClientToScreen(app->window, &at);
    }
    UINT choice = TrackPopupMenu(menu, TPM_NONOTIFY | TPM_RETURNCMD, at.x, at.y, 0, app->window, NULL);
    DestroyMenu(menu);
    return choice;
}

static void open_season_menu(App *app)
{
    const wchar_t *const quarters[] = {L"冬季", L"春季", L"夏季", L"秋季"};
    UINT choice = choose_menu(app, quarters, ARRAYSIZE(quarters));
    if (choice) change_quarter(app, app->page.library.year, (Quarter)(choice - 1));
}

static bool choose_library_item(App *app, LibraryKind kind, size_t index)
{
    LibraryView *view = &app->page.library;
    LibraryPane *pane = &view->panes[kind];
    if (index >= pane->data.count) return false;
    const LibraryItem *old = library_view_item(view, kind);
    if (kind == LIBRARY_ARCHIVE && old && pane->selected != index &&
        ((library_date(old->finished, NULL) && wcscmp(old->finished, view->date) != 0) || library_rating_dirty(view, old))) {
        app->modal = true;
        bool discard = ask(app, L"修改未保存", L"当前作品还有未保存的日期或评分。放弃修改并切换作品？");
        if (discard) library_view_select(view, kind, index);
        end_modal(app);
        return discard;
    }
    if (pane->selected == index) return true;
    library_view_select(view, kind, index);
    pane->detail_scroll = 0;
    if (kind == LIBRARY_BACKLOG && !app->page.sample)
        library_read_links(app->database, pane->data.items[index].id, &view->links);
    return true;
}

static bool apply_library(App *app, LibraryAction action, const LibraryEdit *edit, const wchar_t *message)
{
    LibraryResult result = library_write(app->database, action, edit);
    app->page.notice = result == LIBRARY_OK ? message : library_result_text(result);
    if (result != LIBRARY_OK) {
        app->modal = true;
        MessageBoxW(app->window, library_result_text(result), L"操作未完成", MB_OK | MB_ICONWARNING);
        end_modal(app);
        return false;
    }
    if (action == WORK_FOLLOW || action == WORK_RESTORE) {
        queue_work_sync(app, edit->id);
        queue_age_binding(app, edit->id);
    }
    if (action == WORK_UNFOLLOW || action == WORK_FINISH_FOLLOWING) cancel_age_binding(app, edit->id);
    if (action == WORK_PROGRESS) {
        if (edit->episode) swprintf(app->page.library.progress, ARRAYSIZE(app->page.library.progress), L"%d", edit->episode);
        else app->page.library.progress[0] = 0;
    }
    refresh_data(app, false);
    return true;
}

static void playback_links(App *app, const wchar_t *id, const wchar_t *title, const LibraryLinks *links, bool more, bool followed)
{
    enum { OPEN_TRACKED = 1, OPEN_DIRECT, ADD_ADDRESS, PREFER_ADDRESS, MOVE_ADDRESS, DELETE_ADDRESS, MATCH_AGE };
    const wchar_t *const options[] = {L"用浏览器扩展播放", L"在浏览器中直接打开", L"添加地址", L"设为默认", L"地址上移", L"删除地址", L"从 AGE 自动匹配"};
    app->modal = true;
    UINT choice = more ? choose_menu(app, options, ARRAYSIZE(options) - (!followed || links->count > 0)) : 0;
    bool changed = false;
    if (choice == MATCH_AGE) queue_age_binding(app, id);
    else if (choice == ADD_ADDRESS) changed = dialog_link_form(app->window, app->page.theme, app->database, id, !links->count);
    else if (!more || choice) {
        size_t selected = 0;
        const wchar_t *heading = more ? options[choice - 1] : L"选择播放地址";
        if ((!more && links->count == 1) || dialog_select_link(app->window, app->page.theme, heading, links, &selected)) {
            const LibraryLink *link = &links->items[selected];
            if (choice <= OPEN_DIRECT) {
                PlaybackMode mode = choice == OPEN_TRACKED ? PLAY_EXTENSION : choice == OPEN_DIRECT ? PLAY_BROWSER : PLAY_DEFAULT;
                open_address(app, id, title, link->url, mode, false, 0);
            } else if (choice != DELETE_ADDRESS || ask(app, L"删除播放地址", L"确定删除选中的播放地址？")) {
                LibraryAction action = choice == PREFER_ADDRESS ? LINK_PREFER : choice == MOVE_ADDRESS ? LINK_MOVE : LINK_DELETE;
                LibraryResult result = library_write(app->database, action, &(LibraryEdit){.id = id, .link = link->id});
                app->page.notice = library_result_text(result);
                changed = result == LIBRARY_OK;
            }
        }
    }
    end_modal(app);
    if (changed) {
        app->page.notice = L"播放地址已更新";
        refresh_data(app, false);
    }
}

static void following_links(App *app)
{
    const FollowedWork *work = page_selected_work(&app->page);
    if (!work || app->page.sample) return;
    LibraryLinks links = {0};
    if (library_read_links(app->database, work->id, &links)) {
        playback_links(app, work->id, work->title, &links, true, true);
        library_free_links(&links);
    } else app->page.notice = L"暂时无法读取播放地址";
}

static void connect_browser(App *app)
{
    if (!app->browser) app->browser = browser_start(app->database, app->data, app->window, BROWSER_CHANGED);
    if (!app->browser) { app->page.notice = L"C 版浏览器连接无法启动，请检查本机端口 18744"; return; }
    wchar_t extension[PORTABLE_PATH_LENGTH];
    wchar_t *slash = wcsrchr(app->data, L'\\');
    int prefix = slash ? (int)(slash - app->data) : 0;
    swprintf(extension, ARRAYSIZE(extension), L"%.*ls\\browser-extension-c", prefix, app->data);
    app->modal = true;
    dialog_browser(app->window, app->page.theme, browser_token(app->browser), extension);
    end_modal(app);
}

static void step_field(App *app, size_t index)
{
    LibraryView *view = &app->page.library;
    LibraryField field = (LibraryField)(index / 2);
    int delta = index % 2 ? 1 : -1;
    if (field == FIELD_YEAR) {
        int year = view->year + delta;
        if (year >= 1960 && year <= 2100) change_quarter(app, year, view->quarter);
    } else if (field == FIELD_PROGRESS) {
        int value = (int)wcstol(view->progress, NULL, 10) + delta;
        if (value > 0) swprintf(view->progress, ARRAYSIZE(view->progress), L"%d", min(value, 100000));
        else view->progress[0] = 0;
    } else if (field == FIELD_RATING) {
        const LibraryItem *item = library_view_item(view, LIBRARY_ARCHIVE);
        if (!*view->rating && delta < 0) return;
        wchar_t *end;
        double typed = *view->rating ? wcstod(view->rating, &end) : -.1;
        if (*view->rating && (*end || !isfinite(typed))) typed = item && item->rating >= 0 ? item->rating : -.1;
        typed = fmin(10, fmax(0, typed + .1 * delta));
        swprintf(view->rating, ARRAYSIZE(view->rating), L"%.1f", typed);
    }
}

static void library_item_action(App *app, LibraryKind kind, PageAction action)
{
    LibraryView *view = &app->page.library;
    const LibraryItem *item = library_view_item(view, kind);
    if (!item) return;
    LibraryEdit edit = {.id = item->id};
    if (action == ACTION_LIBRARY_TOGGLE_FOLLOW) {
        if (item->followed) apply_library(app, WORK_UNFOLLOW, &edit, L"已取消追更");
        else if (item->archived) {
            app->modal = true;
            bool yes = ask(app, L"恢复追更", L"恢复追更会移除这部作品的看完日期和感想。确定继续？");
            if (yes) apply_library(app, WORK_FOLLOW, &edit, L"已加入追更");
            end_modal(app);
        } else apply_library(app, WORK_FOLLOW, &edit, L"已加入追更");
    } else if (action == ACTION_LIBRARY_PROGRESS || action == ACTION_LIBRARY_NEXT_EPISODE) {
        wchar_t *end;
        long value = wcstol(view->progress, &end, 10);
        if (!*view->progress) value = 0;
        if (*end || value < 0 || value > 100000) {
            app->page.notice = library_result_text(LIBRARY_INVALID_PROGRESS);
            return;
        }
        edit.episode = (int)value + (action == ACTION_LIBRARY_NEXT_EPISODE && value < 100000);
        apply_library(app, WORK_PROGRESS, &edit, L"观看进度已保存");
    } else if (action == ACTION_LIBRARY_SAVE_RATING) {
        wchar_t *end;
        edit.rating = *view->rating ? wcstod(view->rating, &end) : -1;
        if (*view->rating && (*end || edit.rating < 0)) {
            app->page.notice = library_result_text(LIBRARY_INVALID_RATING);
            return;
        }
        apply_library(app, WORK_SAVE_RATING, &edit, edit.rating < 0 ? L"评分已清空" : L"评分已保存");
    } else if (action == ACTION_LIBRARY_SAVE_DATE) {
        edit.date = view->date;
        apply_library(app, WORK_SAVE_DATE, &edit, L"看完日期已保存");
    } else if (action == ACTION_LIBRARY_RESUME) {
        open_address(app, item->id, item->title, item->resume, PLAY_DEFAULT, true, 0);
    } else if (action == ACTION_LIBRARY_OPEN_LINK || action == ACTION_LIBRARY_LINKS) {
        playback_links(app, item->id, item->title, &view->links, action == ACTION_LIBRARY_LINKS, item->followed);
    } else {
        wchar_t date[16];
        app->modal = true;
        switch (action) {
        case ACTION_LIBRARY_FINISH:
            if (dialog_choose_date(app->window, app->page.theme, NULL, date)) {
                edit.date = date;
                apply_library(app, WORK_FINISH_BACKLOG, &edit, L"已移入已看仓库");
            }
            break;
        case ACTION_LIBRARY_DATE:
            if (dialog_choose_date(app->window, app->page.theme, view->date, date)) wcscpy(view->date, date);
            break;
        case ACTION_LIBRARY_NOTE:
            if (dialog_read_note(app->window, app->page.theme, app->database, app->preferences, item, view->date)) {
                /* The editor also saves its date. Reload both fields from the committed row. */
                if (library_date(item->finished, NULL)) wcscpy(view->date, item->finished);
                else view->date[0] = 0;
                app->page.notice = L"日期和完整感想已保存到本地";
                app->deferred_reload = true;
            }
            break;
        case ACTION_LIBRARY_RESTORE:
            if (ask(app, L"恢复追更", L"恢复追更会移除这条仓库记录，包括看完日期和感想。确定继续？"))
                apply_library(app, WORK_RESTORE, &edit, L"已恢复追更");
            break;
        case ACTION_LIBRARY_REMOVE:
            if (kind == LIBRARY_BACKLOG && ask(app, L"移除补番", L"移除作品及其观看进度？"))
                apply_library(app, WORK_DELETE_BACKLOG, &edit, L"已从补番列表移除");
            if (kind == LIBRARY_ARCHIVE && ask(app, L"删除仓库记录", L"确定删除此仓库记录及完整感想？"))
                apply_library(app, WORK_DELETE_ARCHIVE, &edit, L"已删除仓库记录");
            break;
        default: break;
        }
        end_modal(app);
    }
}

static void invoke_library(App *app, PageHit hit)
{
    LibraryKind kind;
    if (!page_library_kind(app->page.section, &kind)) return;
    LibraryView *view = &app->page.library;
    switch (hit.action) {
    case ACTION_LIBRARY_LIST: view->list = !view->list; view->panes[kind].scroll = 0; return;
    case ACTION_LIBRARY_REFRESH: queue_catalog(app); return;
    case ACTION_LIBRARY_SEASON: open_season_menu(app); return;
    case ACTION_LIBRARY_FIELD:
        if (hit.index < FIELD_COUNT && IsWindowVisible(app->fields[hit.index])) SetFocus(app->fields[hit.index]);
        return;
    case ACTION_LIBRARY_STEP: step_field(app, hit.index); return;
    case ACTION_LIBRARY_CLEAR: {
        unsigned capacity;
        wchar_t *field = library_view_field(view, (LibraryField)hit.index, &capacity);
        if (field) *field = 0;
        if (hit.index == FIELD_QUERY) {
            view->panes[kind].scroll = 0;
            library_view_filter(view);
            SetFocus(app->fields[FIELD_QUERY]);
        }
        return;
    }
    case ACTION_LIBRARY_SELECT:
    case ACTION_LIBRARY_ACTIVATE:
        if (!choose_library_item(app, kind, hit.index) || hit.action == ACTION_LIBRARY_SELECT || kind == LIBRARY_BACKLOG) return;
        hit.action = kind == LIBRARY_SEASON ? ACTION_LIBRARY_TOGGLE_FOLLOW : ACTION_LIBRARY_NOTE;
        break;
    default: break;
    }
    if (app->page.sample) {
        app->page.notice = L"样板中的作品仅用于查看页面外观";
        return;
    }
    if (hit.action == ACTION_LIBRARY_CONNECT) { connect_browser(app); return; }
    if (hit.action == ACTION_LIBRARY_MANUAL || hit.action == ACTION_LIBRARY_SEARCH) {
        LibraryItem added = {0};
        app->modal = true;
        bool saved = hit.action == ACTION_LIBRARY_MANUAL ?
            dialog_manual_work(app->window, app->page.theme, kind, app->database) :
            dialog_search_work(app->window, app->page.theme, kind, app->database, &added);
        end_modal(app);
        if (saved) {
            app->page.notice = L"作品已添加到 C 版";
            refresh_data(app, false);
            if (added.cover_url && *added.cover_url) start_job(app, JOB_COVER, BACKUP_BACKLOG, added.cover_url);
        }
        library_free_item(&added);
        return;
    }
    library_item_action(app, kind, hit.action);
}

static void invoke_action(App *app, PageHit hit)
{
    FollowingPage *page = &app->page;
    if (!page->busy) page->notice = NULL;
    switch (hit.action) {
    case ACTION_NONE: page->link_menu = false; break;
    case ACTION_NAVIGATE: if (hit.index <= PAGE_SETTINGS) show_section(app, (PageSection)hit.index); break;
    case ACTION_CALENDAR: select_view(page, false); break;
    case ACTION_LIST: select_view(page, true); break;
    case ACTION_PREVIOUS: page_show_week(page, app->database, page->monday - 7, false); break;
    case ACTION_NEXT: page_show_week(page, app->database, page->monday + 7, false); break;
    case ACTION_CURRENT: page_show_week(page, app->database, calendar_monday(page->today), true); break;
    case ACTION_SHOW_REMINDER: show_reminder(app); break;
    case ACTION_TOGGLE_REMINDER: toggle_reminder(app); break;
    case ACTION_REMINDER_APPEARANCE: customize_reminder(app); break;
    case ACTION_DETAIL:
        page->detail_preference = page->detail_visible ? 0 : 1;
        page->link_menu = false;
        break;
    case ACTION_REFRESH:
        if (page->sample) refresh_data(app, true);
        else if (!start_job(app, JOB_SYNC, BACKUP_FOLLOWING, NULL) && app->job) {
            app->sync_everything = true;
            page->notice = L"已排队，目录加载完成后同步日程";
        }
        break;
    case ACTION_AIRING:
        if (hit.index < page->following.airing_count) {
            page_select_work(page, page->following.airings[hit.index].work, hit.index);
            page->detail_preference = 1;
        }
        break;
    case ACTION_WORK:
        if (hit.index < page->following.work_count) {
            page_select_work(page, hit.index, SIZE_MAX);
            page->detail_preference = 1;
        }
        break;
    case ACTION_LINK_MENU:
        page->link_menu = !page->link_menu;
        page->link_offset = page->link;
        break;
    case ACTION_LINK_OPTION: {
        const FollowedWork *work = page_selected_work(page);
        if (work && hit.index < work->link_count) page->link = hit.index;
        page->link_menu = false;
        page->focus = -1;
        break;
    }
    case ACTION_PLAY: open_playback(app, false); break;
    case ACTION_RESUME: open_playback(app, true); break;
    case ACTION_MANAGE_FOLLOW_LINKS: following_links(app); break;
    case ACTION_UNFOLLOW_WORK: {
        const FollowedWork *work = page_selected_work(page);
        if (work && !page->sample) apply_library(app, WORK_UNFOLLOW, &(LibraryEdit){.id = work->id}, L"已取消追更");
        break;
    }
    case ACTION_ARCHIVE_FOLLOWING: {
        const FollowedWork *work = page_selected_work(page);
        if (!work || page->sample) break;
        wchar_t date[16];
        app->modal = true;
        if (dialog_choose_date(app->window, page->theme, NULL, date))
            apply_library(app, WORK_FINISH_FOLLOWING, &(LibraryEdit){.id = work->id, .date = date}, L"已移入已看仓库");
        end_modal(app);
        break;
    }
    case ACTION_THEME:
        if (hit.index < THEME_COUNT) page->theme = (Theme)hit.index;
        break;
    case ACTION_APPLY_THEME: store_theme(app); break;
    case ACTION_REVERT_THEME: page->theme = page->saved_theme; break;
    case ACTION_RESET_THEME: page->theme = THEME_SODA; break;
    case ACTION_BACKUP_IMPORT: choose_backup(app, true, BACKUP_FOLLOWING); break;
    case ACTION_BACKUP_EXPORT:
        if (hit.index <= BACKUP_ARCHIVE) choose_backup(app, false, (BackupKind)hit.index);
        break;
    case ACTION_SCROLL_X:
    case ACTION_SCROLL_Y:
    case ACTION_SCROLL_DETAIL:
        page_scroll_track(page, hit.action, page->mouse_x, page->mouse_y);
        break;
    default: invoke_library(app, hit); break;
    }
    reminder_window_theme(app->reminder, page->theme);
    refresh_window(app);
}

static void focus_next(App *app, bool backwards)
{
    FollowingPage *page = &app->page;
    if (!page->hit_count) return;
    int count = (int)page->hit_count;
    int index = page->focus;
    if (index < 0 || index >= count) index = backwards ? 0 : -1;
    for (int offset = 0; offset < count; ++offset) {
        index = (index + (backwards ? -1 : 1) + count) % count;
        PageAction action = page->hits[index].action;
        if (page->link_menu && action != ACTION_LINK_OPTION) continue;
        if (action == ACTION_SCROLL_X || action == ACTION_SCROLL_Y || action == ACTION_SCROLL_DETAIL) continue;
        page->focus = index;
        refresh_window(app);
        return;
    }
}

static LRESULT CALLBACK input_proc(HWND control, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR subclass, DWORD_PTR data)
{
    (void)subclass;
    App *app = (App *)data;
    LibraryField field = (LibraryField)(GetDlgCtrlID(control) - LIBRARY_INPUT);
    if (message == WM_KEYDOWN) {
        if (wparam == VK_TAB) {
            SetFocus(app->window);
            focus_next(app, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        if (wparam == VK_F5) { refresh_data(app, true); return 0; }
        if (wparam == VK_RETURN && field != FIELD_QUERY) {
            PageAction action = field == FIELD_PROGRESS ? ACTION_LIBRARY_PROGRESS :
                                field == FIELD_DATE ? ACTION_LIBRARY_SAVE_DATE : ACTION_LIBRARY_SAVE_RATING;
            if (field == FIELD_YEAR) commit_year(app);
            else invoke_action(app, (PageHit){.action = action});
            refresh_window(app);
            return 0;
        }
        if ((wparam == VK_UP || wparam == VK_DOWN) && (field == FIELD_YEAR || field == FIELD_RATING || field == FIELD_PROGRESS)) {
            step_field(app, (size_t)field * 2 + (wparam == VK_UP));
            refresh_window(app);
            return 0;
        }
    }
    if (message == WM_CHAR && (wparam == L'\r' || wparam == L'\t')) return 0;
    return DefSubclassProc(control, message, wparam, lparam);
}

static void library_inputs(App *app)
{
    static const wchar_t *const cues[] = {L"搜索当前季度番剧（中文名 / 原名）", L"年份", L"尚未开始", L"YYYY-MM-DD", L"未评分"};
    for (LibraryField field = FIELD_QUERY; field < FIELD_COUNT; ++field) {
        unsigned capacity;
        library_view_field(&app->page.library, field, &capacity);
        DWORD style = WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL;
        if (field == FIELD_YEAR || field == FIELD_PROGRESS) style |= ES_NUMBER;
        app->fields[field] = CreateWindowExW(0, L"EDIT", L"", style, 0, 0, 0, 0, app->window,
            (HMENU)(INT_PTR)(LIBRARY_INPUT + field), GetModuleHandleW(NULL), NULL);
        if (!app->fields[field]) continue;
        SendMessageW(app->fields[field], EM_LIMITTEXT, capacity - 1, 0);
        SendMessageW(app->fields[field], EM_SETCUEBANNER, TRUE, (LPARAM)cues[field]);
        SetWindowSubclass(app->fields[field], input_proc, 1, (DWORD_PTR)app);
    }
}

static void position_inputs(App *app, UINT dpi)
{
    if (!app->input_color || app->input_theme != app->page.theme) {
        if (app->input_color) DeleteObject(app->input_color);
        app->input_theme = app->page.theme;
        app->input_color = CreateSolidBrush(dialog_rgb(page_palette(app->page.theme)->surface));
    }
    if (app->input_dpi != dpi) {
        HFONT previous = app->input_font;
        app->input_dpi = dpi;
        app->input_font = CreateFontW(-MulDiv(13, (int)dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
        for (LibraryField field = FIELD_QUERY; field < FIELD_COUNT; ++field)
            SendMessageW(app->fields[field], WM_SETFONT, (WPARAM)app->input_font, TRUE);
        if (previous) DeleteObject(previous);
    }
    app->updating_inputs = true;
    for (LibraryField field = FIELD_QUERY; field < FIELD_COUNT; ++field) {
        HWND edit = app->fields[field];
        Rect rect = app->page.library.fields[field];
        if (!edit) continue;
        if (width_of(rect) <= 0 || height_of(rect) <= 0) {
            if (GetFocus() == edit) SetFocus(app->window);
            if (IsWindowVisible(edit)) ShowWindow(edit, SW_HIDE);
            continue;
        }
        unsigned capacity;
        const wchar_t *value = library_view_field(&app->page.library, field, &capacity);
        wchar_t current[160];
        GetWindowTextW(edit, current, capacity);
        if (wcscmp(value, current) != 0) {
            SetWindowTextW(edit, value);
            SendMessageW(edit, EM_SETSEL, -1, -1);
        }
        float scale = (float)dpi / 96;
        int x = (int)(rect.left * scale + .5f), y = (int)(rect.top * scale + 2.5f);
        int width = (int)(width_of(rect) * scale), height = (int)(height_of(rect) * scale);
        RECT previous;
        GetWindowRect(edit, &previous);
        MapWindowPoints(NULL, app->window, (POINT *)&previous, 2);
        if (!IsWindowVisible(edit) || previous.left != x || previous.top != y ||
            previous.right - previous.left != width || previous.bottom - previous.top != height) {
            SetWindowPos(edit, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }
    app->updating_inputs = false;
}

static void move_pointer(App *app, LPARAM coords)
{
    UINT dpi = GetDpiForWindow(app->window);
    float scale = 96.f / (float)(dpi ? dpi : 96);
    app->page.mouse_x = GET_X_LPARAM(coords) * scale;
    app->page.mouse_y = GET_Y_LPARAM(coords) * scale;
}

static void paint_window(App *app)
{
    PAINTSTRUCT paint;
    BeginPaint(app->window, &paint);
    RECT client;
    GetClientRect(app->window, &client);
    UINT dpi = GetDpiForWindow(app->window);
    if (!dpi) dpi = 96;
    if (graphics_window(&app->graphics, app->window, (UINT)client.right, (UINT)client.bottom, dpi)) {
        graphics_begin(&app->graphics);
        page_render(&app->page, &app->graphics, (float)client.right * 96 / (float)dpi,
                    (float)client.bottom * 96 / (float)dpi);
        if (!graphics_end(&app->graphics) && !app->graphics.target) refresh_window(app);
    }
    EndPaint(app->window, &paint);
    position_inputs(app, dpi);
}

static void update_date(App *app)
{
    if (app->page.sample) return;
    Day today = calendar_today();
    if (today != app->page.today) {
        app->page.today = today;
        if (app->page.tracking_this_week) app->page.monday = calendar_monday(today);
        refresh_data(app, false);
    } else if (IsWindowVisible(app->window) && !app->page.link_menu && !app->modal) {
        page_reload(&app->page, app->database, false);
        refresh_window(app);
    }
}

static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        App *app = ((const CREATESTRUCTW *)lparam)->lpCreateParams;
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)app);
    }
    App *app = (App *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!app) return DefWindowProcW(window, message, wparam, lparam);
    FollowingPage *page = &app->page;
    if (app->taskbar_created && message == app->taskbar_created) {
        add_icon(app);
        return 0;
    }
    switch (message) {
    case WM_CREATE:
        app->taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
        app->icon = (NOTIFYICONDATAW){ .cbSize = sizeof app->icon, .hWnd = window, .uID = TRAY_ICON,
            .uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP, .uCallbackMessage = TRAY_EVENT,
            .hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(APP_ICON)) };
        wcscpy(app->icon.szTip, page->sample ? L"AniDesk C 版 · 样板" : app_name);
        add_icon(app);
        app->reminder = reminder_window_create(app->database, app->data, app->preferences,
            page->theme, app->reminder_appearance, page->sample, page->reminder_enabled, open_reminder_address, app);
        library_inputs(app);
        SetTimer(window, DATE_TIMER, 60000, NULL);
        if (!page->sample && browser_configured(app->data))
            app->browser = browser_start(app->database, app->data, window, BROWSER_CHANGED);
        return 0;
    case WM_CTLCOLOREDIT:
        if (app->input_color) {
            const Palette *p = page_palette(page->theme);
            SetTextColor((HDC)wparam, dialog_rgb(p->text));
            SetBkColor((HDC)wparam, dialog_rgb(p->surface));
            return (LRESULT)app->input_color;
        }
        break;
    case WM_COMMAND: {
        int field = (int)LOWORD(wparam) - LIBRARY_INPUT;
        if (field < 0 || field >= FIELD_COUNT || app->updating_inputs) return 0;
        if (HIWORD(wparam) == EN_CHANGE) {
            unsigned capacity;
            wchar_t *value = library_view_field(&page->library, (LibraryField)field, &capacity);
            GetWindowTextW(app->fields[field], value, capacity);
            if (field == FIELD_QUERY) {
                library_view_filter(&page->library);
                page->library.panes[LIBRARY_SEASON].scroll = 0;
            }
            refresh_window(app);
        } else if (HIWORD(wparam) == EN_SETFOCUS) {
            for (size_t i = 0; i < page->hit_count; ++i) {
                if (page->hits[i].action == ACTION_LIBRARY_FIELD && page->hits[i].index == (size_t)field)
                    page->focus = (int)i;
            }
            refresh_window(app);
        } else if (HIWORD(wparam) == EN_KILLFOCUS && field == FIELD_YEAR) commit_year(app);
        return 0;
    }
    case WM_ERASEBKGND: return TRUE;
    case WM_PAINT: paint_window(app); return 0;
    case WM_SIZE: refresh_window(app); return 0;
    case WM_GETMINMAXINFO: {
        UINT dpi = GetDpiForWindow(window);
        if (!dpi) dpi = 96;
        MINMAXINFO *limits = (MINMAXINFO *)lparam;
        limits->ptMinTrackSize.x = MulDiv(900, (int)dpi, 96);
        limits->ptMinTrackSize.y = MulDiv(620, (int)dpi, 96);
        return 0;
    }
    case WM_DPICHANGED: {
        const RECT *next = (const RECT *)lparam;
        SetWindowPos(window, NULL, next->left, next->top, next->right - next->left,
                     next->bottom - next->top, SWP_NOZORDER | SWP_NOACTIVATE);
        refresh_window(app);
        return 0;
    }
    case WM_MOUSEMOVE: {
        PageHit previous = page_hit_at(page, page->mouse_x, page->mouse_y);
        move_pointer(app, lparam);
        PageHit next = page_hit_at(page, page->mouse_x, page->mouse_y);
        SetCursor(LoadCursorW(NULL, next.action == ACTION_NONE ? IDC_ARROW : IDC_HAND));
        TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        if (app->dragging) {
            page_scroll_track(page, app->dragging, page->mouse_x, page->mouse_y);
            refresh_window(app);
        } else if (next.action != previous.action || next.index != previous.index) {
            refresh_window(app);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (!app->dragging) {
            page->mouse_x = page->mouse_y = -1;
            refresh_window(app);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(window);
        move_pointer(app, lparam);
        PageHit hit = page_hit_at(page, page->mouse_x, page->mouse_y);
        page->focus = -1;
        if (hit.action == ACTION_SCROLL_X || hit.action == ACTION_SCROLL_Y || hit.action == ACTION_SCROLL_DETAIL) {
            app->dragging = hit.action;
            SetCapture(window);
        }
        invoke_action(app, hit);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        move_pointer(app, lparam);
        PageHit hit = page_hit_at(page, page->mouse_x, page->mouse_y);
        if (hit.action == ACTION_LIBRARY_SELECT) {
            hit.action = ACTION_LIBRARY_ACTIVATE;
            invoke_action(app, hit);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (app->dragging) ReleaseCapture();
        app->dragging = ACTION_NONE;
        return 0;
    case WM_CAPTURECHANGED: app->dragging = ACTION_NONE; return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(window, &point);
        UINT dpi = GetDpiForWindow(window);
        float scale = 96.f / (float)(dpi ? dpi : 96);
        float amount = GET_WHEEL_DELTA_WPARAM(wparam) * (message == WM_MOUSEHWHEEL ? .35f : -.35f);
        page_scroll(page, (float)point.x * scale, (float)point.y * scale, amount,
                    message == WM_MOUSEHWHEEL || (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) != 0);
        refresh_window(app);
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam == VK_TAB) focus_next(app, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        if (wparam == VK_F5) refresh_data(app, true);
        if (wparam == 'F' && page->section == PAGE_SEASON && (GetKeyState(VK_CONTROL) & 0x8000))
            SetFocus(app->fields[FIELD_QUERY]);
        if ((wparam == VK_RETURN || wparam == VK_SPACE) && page->focus >= 0 && (size_t)page->focus < page->hit_count) {
            invoke_action(app, page->hits[page->focus]);
        }
        if (wparam == VK_ESCAPE && page->link_menu) {
            page->link_menu = false;
            page->focus = -1;
            refresh_window(app);
        }
        if (wparam == 'Q' && (GetKeyState(VK_CONTROL) & 0x8000)) request_exit(app);
        return 0;
    case WM_TIMECHANGE: update_date(app); return 0;
    case WM_TIMER:
        if (wparam == DATE_TIMER) update_date(app);
        return 0;
    case TRAY_EVENT:
        switch (LOWORD(lparam)) {
        case NIN_SELECT:
        case NIN_KEYSELECT: show_window(app); break;
        case WM_LBUTTONUP: if (!app->version_four) show_window(app); break;
        case WM_CONTEXTMENU: tray_menu(app, wparam); break;
        case WM_RBUTTONUP: if (!app->version_four) tray_menu(app, 0); break;
        }
        return 0;
    case SHOW_EXISTING: show_window(app); return 0;
    case JOB_DONE: finish_job(app); return 0;
    case AGE_DONE: finish_age_job(app); return 0;
    case JOB_CATALOG_READY:
        if (app->job && app->job->operation == JOB_CATALOG && page->library.year == app->job->year &&
            page->library.quarter == app->job->quarter) {
            page->notice = L"目录已更新，正在缓存海报";
            refresh_data(app, false);
        }
        return 0;
    case JOB_COVER_READY:
        graphics_drop_images(&app->graphics);
        reminder_window_refresh(app->reminder, true);
        refresh_window(app);
        return 0;
    case BROWSER_CHANGED:
        refresh_data(app, false);
        return 0;
    case WM_CLOSE:
        if (app->in_tray) ShowWindow(window, SW_HIDE);
        else request_exit(app);
        return 0;
    case WM_DESTROY:
        KillTimer(window, DATE_TIMER);
        reminder_window_enable(app->reminder, false);
        player_close(app->player);
        browser_close(app->browser);
        app->browser = NULL;
        if (app->input_font) DeleteObject(app->input_font);
        if (app->input_color) DeleteObject(app->input_color);
        if (app->in_tray) Shell_NotifyIconW(NIM_DELETE, &app->icon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static int render_preview(Theme theme, const wchar_t *path, const wchar_t *layout)
{
    Graphics graphics;
    if (!graphics_init(&graphics, NULL)) return 2;
    bool reminder_list = wcscmp(layout, L"reminder-list") == 0;
    bool reminder_cinema = wcscmp(layout, L"reminder-cinema") == 0;
    if (wcscmp(layout, L"reminder") == 0 || reminder_list || reminder_cinema) {
        ReminderStyle style = reminder_list ? REMINDER_LIST : reminder_cinema ? REMINDER_CINEMA : REMINDER_CARDS;
        bool success = reminder_preview(&graphics, theme, style, path);
        graphics_release(&graphics);
        return success ? 0 : 2;
    }
    bool player_compact = wcscmp(layout, L"player-compact") == 0;
    bool player_fullscreen = wcscmp(layout, L"player-fullscreen") == 0;
    if (wcscmp(layout, L"player") == 0 || player_compact || player_fullscreen) {
        IWICBitmap *bitmap = NULL;
        unsigned width = player_compact ? 540 : player_fullscreen ? 1280 : 1180;
        unsigned height = player_compact ? 378 : player_fullscreen ? 720 : 760;
        bool success = graphics_bitmap(&graphics, width, height, &bitmap);
        if (success) {
            PlayerEpisode episodes[12] = {0};
            for (size_t i = 0; i < ARRAYSIZE(episodes); ++i) episodes[i].number = (int)i + 1;
            PlayerUi ui = {.theme = theme, .title = L"海风邮局", .status = L"已记录至 09:42",
                .has_media = true, .page_available = true, .preview_image = 110u + (unsigned)theme,
                .episode = 3, .episode_count = ARRAYSIZE(episodes), .episodes = episodes, .episodes_open = player_compact,
                .fullscreen = player_fullscreen,
                .elapsed = 582, .duration = 1446, .buffered = 866, .volume = .72};
            graphics_begin(&graphics);
            player_ui_render(&ui, &graphics, (float)width, (float)height);
            if (!player_fullscreen) player_ui_render_transport(&ui, &graphics);
            success = graphics_end(&graphics) && graphics_save_png(&graphics, bitmap, path);
        }
        if (bitmap) IWICBitmap_Release(bitmap);
        graphics_release(&graphics);
        return success ? 0 : 2;
    }
    bool compact = wcscmp(layout, L"compact") == 0;
    unsigned width = compact ? 900 : 1440;
    bool library_preview = wcscmp(layout, L"season") == 0 || wcscmp(layout, L"season-list") == 0 ||
                           wcscmp(layout, L"backlog") == 0 || wcscmp(layout, L"archive") == 0;
    unsigned height = compact ? 620 : library_preview ? 900 : 690;
    IWICBitmap *bitmap = NULL;
    FollowingPage page;
    SYSTEMTIME reference = {.wYear = 2026, .wMonth = 11, .wDay = 30};
    page_init(&page, calendar_day(reference), theme, true);
    page_reload(&page, L"", false);
    page_select_work(&page, 0, wcscmp(layout, L"list") == 0 ? SIZE_MAX : 0);
    page.show_list = wcscmp(layout, L"list") == 0;
    if (wcscmp(layout, L"settings") == 0) page.section = PAGE_SETTINGS;
    if (library_preview) {
        if (wcsncmp(layout, L"season", 6) == 0) page.section = PAGE_SEASON;
        else page.section = wcscmp(layout, L"backlog") == 0 ? PAGE_BACKLOG : PAGE_ARCHIVE;
        LibraryKind kind;
        page_library_kind(page.section, &kind);
        library_view_load(&page.library, L"", kind, true, false);
        page.library.list = wcscmp(layout, L"season-list") == 0;
    }
    bool success = page.status == SCHEDULE_OK && graphics_bitmap(&graphics, width, height, &bitmap);
    if (success) {
        graphics_begin(&graphics);
        page_render(&page, &graphics, (float)width, (float)height);
        success = graphics_end(&graphics) && graphics_save_png(&graphics, bitmap, path);
    }
    if (bitmap) IWICBitmap_Release(bitmap);
    graphics_release(&graphics);
    free_following(&page.following);
    library_view_free(&page.library);
    return success ? 0 : 2;
}

static int run_window(HINSTANCE instance, int show, App *app)
{
    const wchar_t *class_name = app->page.sample ? L"AniDesk.C.Following.Sample" : L"AniDesk.C.Following";
    const wchar_t *mutex_name = app->page.sample ? L"Local\\AniDesk.C.Following.Sample" : L"Local\\AniDesk.C.Following";
    HANDLE running = CreateMutexW(NULL, FALSE, mutex_name);
    if (!running) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(class_name, NULL);
        if (existing) {
            DWORD process = 0;
            GetWindowThreadProcessId(existing, &process);
            AllowSetForegroundWindow(process);
            PostMessageW(existing, SHOW_EXISTING, 0, 0);
        }
        CloseHandle(running);
        return 0;
    }

    WNDCLASSEXW type = { .cbSize = sizeof type, .style = CS_DBLCLKS, .lpfnWndProc = window_proc, .hInstance = instance,
        .hIcon = LoadIconW(instance, MAKEINTRESOURCEW(APP_ICON)), .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = class_name };
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    UINT dpi = GetDpiForSystem();
    RECT frame = {0, 0, MulDiv(1440, (int)dpi, 96), MulDiv(900, (int)dpi, 96)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, 0, dpi);
    int frame_width = min(frame.right - frame.left, work.right - work.left);
    int frame_height = min(frame.bottom - frame.top, work.bottom - work.top);
    HWND window = RegisterClassExW(&type) ? CreateWindowW(class_name,
                    app->page.sample ? L"AniDesk C 版 · 样板" : app_name, style,
                    CW_USEDEFAULT, CW_USEDEFAULT, frame_width, frame_height, NULL, NULL, instance, app) : NULL;
    if (!window) {
        CloseHandle(running);
        MessageBoxW(NULL, L"无法创建追更窗口。", app_name, MB_OK | MB_ICONERROR);
        return 1;
    }
    ShowWindow(window, show);
    SetFocus(window);
    MSG event;
    int result;
    while ((result = GetMessageW(&event, NULL, 0, 0)) > 0) {
        TranslateMessage(&event);
        DispatchMessageW(&event);
    }
    CloseHandle(running);
    return result < 0 ? 1 : (int)event.wParam;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR arguments, int show)
{
    (void)previous;
    (void)arguments;
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    App app = {0};
    if (!argv || !portable_paths(&app)) {
        if (argv) LocalFree(argv);
        return 1;
    }
    Day today = calendar_today();
    if (argc == 2 && wcscmp(argv[1], L"--check-data") == 0) {
        Following data;
        int status = load_following(app.database, calendar_monday(today), &data);
        free_following(&data);
        LocalFree(argv);
        return status;
    }
    if (argc == 2 && wcscmp(argv[1], L"--prepare-data") == 0) {
        sync_restore_cache_files(app.database, app.data);
        sqlite3 *db = storage_read(app.database);
        int status = db && storage_has_table(db, "c_schedule_cache") ? 0 : 2;
        sqlite3_close(db);
        LocalFree(argv);
        return status;
    }
    if (argc == 2 && wcscmp(argv[1], L"--sync") == 0) {
        sync_restore_cache_files(app.database, app.data);
        SyncReport report = sync_schedule(app.database, NULL, NULL, NULL);
        sync_message(report, app.job_status, ARRAYSIZE(app.job_status));
        fwprintf(stderr, L"AniList=%d Bangumi=%d bangumi-data=%d\n",
                 report.anilist_status, report.bangumi_status, report.broadcasts_status);
        fwprintf(stderr, L"%ls\n", app.job_status);
        LocalFree(argv);
        return report.storage_error ? 2 : report.failed ? 3 : 0;
    }
    if (argc == 3 && wcscmp(argv[1], L"--import-backup") == 0) {
        BackupResult result;
        bool ok = backup_import(app.database, app.data, argv[2], &result);
        fwprintf(stderr, L"%ls\n", result.message);
        LocalFree(argv);
        return ok ? 0 : 2;
    }
    if (argc == 4 && wcscmp(argv[1], L"--export-backup") == 0) {
        BackupKind kind;
        BackupResult result;
        bool known = backup_kind(argv[2], &kind);
        bool ok = known && backup_export(app.database, argv[3], kind, &result);
        if (known) fwprintf(stderr, L"%ls\n", result.message);
        LocalFree(argv);
        return ok ? 0 : 2;
    }

    HRESULT apartment = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment)) {
        LocalFree(argv);
        return 2;
    }
    int result = 2;
    INITCOMMONCONTROLSEX controls = {.dwSize = sizeof controls, .dwICC = ICC_WIN95_CLASSES | ICC_DATE_CLASSES};
    InitCommonControlsEx(&controls);
    Theme theme = saved_theme(&app);
    if ((argc == 4 || argc == 5) && wcscmp(argv[1], L"--preview") == 0) {
        if (parse_theme(argv[2], &theme)) result = render_preview(theme, argv[3], argc == 5 ? argv[4] : L"calendar");
    } else if (argc == 1 || (argc == 2 && wcscmp(argv[1], L"--demo") == 0)) {
        page_init(&app.page, today, theme, argc == 2);
        app.reminder_appearance = reminder_appearance_read(app.page.sample ? NULL : app.preferences);
        if (!app.page.sample) {
            app.page.reminder_enabled = GetPrivateProfileIntW(L"overlay", L"enabled", 1, app.preferences) != 0;
            sync_restore_cache_files(app.database, app.data);
        }
        page_reload(&app.page, app.database, false);
        if (app.page.sample && app.page.following.airing_count) page_select_work(&app.page, 0, 0);
        if (graphics_init(&app.graphics, app.data)) {
            result = run_window(instance, show, &app);
            graphics_release(&app.graphics);
        } else {
            MessageBoxW(NULL, L"无法初始化 Direct2D 追更界面。", app_name, MB_OK | MB_ICONERROR);
        }
        reminder_window_destroy(app.reminder);
        free_following(&app.page.following);
        library_view_free(&app.page.library);
        free(app.sync_due);
        while (app.age_queue) {
            AgeJob *queued = app.age_queue;
            app.age_queue = queued->next;
            free_age_job(queued);
        }
    }
    CoUninitialize();
    LocalFree(argv);
    return result;
}

#include "library_dialogs.h"
#include "catalog.h"
#include "dialog_ids.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wctype.h>

COLORREF dialog_rgb(unsigned rgb)
{
    return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
}

void dialog_colors_open(DialogColors *colors, Theme theme)
{
    *colors = (DialogColors){theme, CreateSolidBrush(dialog_rgb(page_palette(theme)->surface))};
}

void dialog_colors_close(DialogColors *colors)
{
    if (colors->surface) DeleteObject(colors->surface);
}

INT_PTR dialog_color(DialogColors *colors, UINT message, WPARAM wparam)
{
    if (message != WM_CTLCOLORDLG && message != WM_CTLCOLORSTATIC &&
        message != WM_CTLCOLOREDIT && message != WM_CTLCOLORLISTBOX && message != WM_CTLCOLORBTN) return FALSE;
    const Palette *p = page_palette(colors->theme);
    SetTextColor((HDC)wparam, dialog_rgb(p->text));
    SetBkColor((HDC)wparam, dialog_rgb(p->surface));
    return (INT_PTR)colors->surface;
}

bool dialog_file(HWND window, bool save, const wchar_t *filter, const wchar_t *extension,
                 wchar_t *path, DWORD capacity)
{
    OPENFILENAMEW dialog = {.lStructSize = sizeof dialog, .hwndOwner = window, .lpstrFilter = filter,
        .lpstrFile = path, .nMaxFile = capacity, .lpstrDefExt = extension,
        .Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST)};
    return (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) != FALSE;
}

void dialog_trim(wchar_t *text)
{
    const wchar_t *start = text;
    while (iswspace(*start)) ++start;
    size_t length = wcslen(start);
    while (length && iswspace(start[length - 1])) --length;
    wmemmove(text, start, length);
    text[length] = 0;
}

typedef enum { FORM_MANUAL, FORM_LINK, FORM_BROWSER } FormKind;

typedef struct {
    DialogColors colors;
    FormKind mode;
    LibraryKind kind;
    const wchar_t *database, *id, *token, *extension;
    bool first;
    wchar_t cover[PORTABLE_PATH_LENGTH];
} Form;

static void configure_form(HWND window, const Form *form)
{
    SendDlgItemMessageW(window, FORM_ONE, EM_LIMITTEXT, 4096, 0);
    SendDlgItemMessageW(window, FORM_TWO, EM_LIMITTEXT, 255, 0);
    SendDlgItemMessageW(window, FORM_THREE, EM_LIMITTEXT, 10, 0);
    if (form->mode == FORM_MANUAL) {
        SetWindowTextW(window, form->kind == LIBRARY_BACKLOG ? L"手动添加补番" : L"手动加入已看仓库");
        SetDlgItemTextW(window, FORM_INSTRUCTIONS, L"输入作品名称。还可以填写原名并选择一张本地封面。");
        SetDlgItemTextW(window, FORM_LABEL_ONE, L"名称（必填）");
        SetDlgItemTextW(window, FORM_LABEL_TWO, L"原名（选填）");
        SendDlgItemMessageW(window, FORM_ONE, EM_LIMITTEXT, 255, 0);
        if (form->kind == LIBRARY_ARCHIVE) {
            wchar_t date[16];
            library_view_today(date);
            SetDlgItemTextW(window, FORM_LABEL_THREE, L"看完日期 YYYY-MM-DD");
            SetDlgItemTextW(window, FORM_THREE, date);
        } else {
            ShowWindow(GetDlgItem(window, FORM_THREE), SW_HIDE);
            ShowWindow(GetDlgItem(window, FORM_LABEL_THREE), SW_HIDE);
        }
    } else {
        ShowWindow(GetDlgItem(window, FORM_THREE), SW_HIDE);
        ShowWindow(GetDlgItem(window, FORM_LABEL_THREE), SW_HIDE);
        if (form->mode == FORM_LINK) {
            SetWindowTextW(window, L"添加播放地址");
            SetDlgItemTextW(window, FORM_INSTRUCTIONS, L"保存一条网页播放地址。首次添加会设为默认地址。");
            SetDlgItemTextW(window, FORM_LABEL_ONE, L"HTTP/HTTPS 地址");
            SetDlgItemTextW(window, FORM_LABEL_TWO, L"地址名称");
            SetDlgItemTextW(window, FORM_TWO, form->first ? L"默认地址" : L"播放地址");
            ShowWindow(GetDlgItem(window, FORM_BROWSE), SW_HIDE);
        } else {
            SetWindowTextW(window, L"连接浏览器 · AniDesk C 版");
            SetDlgItemTextW(window, FORM_INSTRUCTIONS,
                L"在 Chrome 或 Edge 的扩展管理页加载 C 版扩展。将连接码粘贴到扩展中，打开 AGE 播放页后绑定作品。");
            SetDlgItemTextW(window, FORM_LABEL_ONE, L"C 版连接码");
            SetDlgItemTextW(window, FORM_ONE, form->token);
            SendDlgItemMessageW(window, FORM_ONE, EM_SETREADONLY, TRUE, 0);
            ShowWindow(GetDlgItem(window, FORM_TWO), SW_HIDE);
            ShowWindow(GetDlgItem(window, FORM_LABEL_TWO), SW_HIDE);
            ShowWindow(GetDlgItem(window, IDCANCEL), SW_HIDE);
            SetDlgItemTextW(window, FORM_BROWSE, L"打开 C 版扩展目录");
            SetDlgItemTextW(window, IDOK, L"复制连接码");
        }
    }
}

static void copy_token(HWND window, const wchar_t *token)
{
    size_t size = (wcslen(token) + 1) * sizeof *token;
    HGLOBAL buffer = GlobalAlloc(GMEM_MOVEABLE, size);
    wchar_t *text = buffer ? GlobalLock(buffer) : NULL;
    if (text) {
        wcscpy(text, token);
        GlobalUnlock(buffer);
        if (OpenClipboard(window)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, buffer)) buffer = NULL;
            CloseClipboard();
        }
    }
    if (buffer) {
        GlobalFree(buffer);
        MessageBoxW(window, L"剪贴板暂不可用。可选中连接码后使用 Ctrl+C。", L"连接浏览器", MB_OK | MB_ICONWARNING);
    } else {
        SetDlgItemTextW(window, IDOK, L"已复制");
    }
}

static INT_PTR CALLBACK form_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    Form *form = (Form *)GetWindowLongPtrW(window, DWLP_USER);
    if (message == WM_INITDIALOG) {
        form = (Form *)lparam;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)form);
        configure_form(window, form);
        return TRUE;
    }
    if (!form) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message != WM_COMMAND) return dialog_color(&form->colors, message, wparam);
    if (LOWORD(wparam) == FORM_BROWSE && form->mode == FORM_MANUAL) {
        if (dialog_file(window, false, L"图片\0*.png;*.jpg;*.jpeg;*.webp;*.gif\0", NULL,
                        form->cover, ARRAYSIZE(form->cover))) {
            SetDlgItemTextW(window, FORM_BROWSE, L"已选择封面 · 点击更换");
        }
        return TRUE;
    }
    if (LOWORD(wparam) == FORM_BROWSE && form->mode == FORM_BROWSER) {
        if ((INT_PTR)ShellExecuteW(window, L"open", form->extension, NULL, NULL, SW_SHOWNORMAL) <= 32)
            MessageBoxW(window, L"找不到 C 版扩展目录，请检查 build\\browser-extension-c。", L"连接浏览器", MB_OK | MB_ICONWARNING);
        return TRUE;
    }
    if (LOWORD(wparam) != IDOK) return FALSE;
    if (form->mode == FORM_BROWSER) {
        copy_token(window, form->token);
        return TRUE;
    }
    wchar_t one[4097], two[256], date[16];
    GetDlgItemTextW(window, FORM_ONE, one, ARRAYSIZE(one));
    GetDlgItemTextW(window, FORM_TWO, two, ARRAYSIZE(two));
    GetDlgItemTextW(window, FORM_THREE, date, ARRAYSIZE(date));
    dialog_trim(one); dialog_trim(two); dialog_trim(date);
    LibraryResult result;
    if (form->mode == FORM_LINK) {
        result = library_write(form->database, LINK_ADD, &(LibraryEdit){.id = form->id, .url = one, .name = two});
    } else {
        result = library_write(form->database, form->kind == LIBRARY_BACKLOG ? WORK_ADD_BACKLOG : WORK_ADD_ARCHIVE,
            &(LibraryEdit){.title = one, .original = two, .date = date, .cover_file = form->cover});
    }
    if (result == LIBRARY_OK) EndDialog(window, IDOK);
    else MessageBoxW(window, library_result_text(result), L"保存失败", MB_OK | MB_ICONWARNING);
    return TRUE;
}

static bool show_form(HWND parent, Theme theme, Form *form)
{
    dialog_colors_open(&form->colors, theme);
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(DIALOG_FORM), parent, form_proc, (LPARAM)form);
    dialog_colors_close(&form->colors);
    return result == IDOK;
}

bool dialog_manual_work(HWND parent, Theme theme, LibraryKind kind, const wchar_t *database)
{
    Form form = {.mode = FORM_MANUAL, .kind = kind, .database = database};
    return show_form(parent, theme, &form);
}

bool dialog_link_form(HWND parent, Theme theme, const wchar_t *database, const wchar_t *id, bool first)
{
    Form form = {.mode = FORM_LINK, .database = database, .id = id, .first = first};
    return show_form(parent, theme, &form);
}

void dialog_browser(HWND parent, Theme theme, const wchar_t *token, const wchar_t *extension)
{
    Form form = {.mode = FORM_BROWSER, .token = token, .extension = extension};
    show_form(parent, theme, &form);
}

typedef struct {
    DialogColors colors;
    LibraryKind kind;
    const wchar_t *database;
    HWND window;
    HANDLE thread;
    volatile LONG cancel;
    bool closing, remote, local;
    wchar_t query[160];
    LibraryItems results, incoming;
    LibraryItem *added;
} SearchDialog;

static const UINT search_finished = WM_APP + 30;

static DWORD WINAPI search_worker(void *argument)
{
    SearchDialog *dialog = argument;
    Catalog catalog;
    catalog_open(&catalog, &dialog->cancel);
    dialog->remote = catalog_search(&catalog, dialog->query, &dialog->incoming);
    catalog_close(&catalog);
    dialog->local = !dialog->remote && !http_cancelled(&dialog->cancel) &&
        library_search_local(dialog->database, dialog->query, &dialog->incoming);
    PostMessageW(dialog->window, search_finished, 0, 0);
    return 0;
}

static void search_start(SearchDialog *dialog)
{
    if (dialog->thread) return;
    HWND window = dialog->window;
    GetDlgItemTextW(window, SEARCH_QUERY, dialog->query, ARRAYSIZE(dialog->query));
    dialog_trim(dialog->query);
    if (!*dialog->query) return;
    EnableWindow(GetDlgItem(window, SEARCH_RUN), FALSE);
    EnableWindow(GetDlgItem(window, IDOK), FALSE);
    SetDlgItemTextW(window, SEARCH_STATUS, L"正在搜索 Bangumi…");
    InterlockedExchange(&dialog->cancel, 0);
    dialog->thread = CreateThread(NULL, 0, search_worker, dialog, 0, NULL);
    if (!dialog->thread) {
        EnableWindow(GetDlgItem(window, SEARCH_RUN), TRUE);
        SetDlgItemTextW(window, SEARCH_STATUS, L"无法启动搜索，请重试。");
    }
}

static void populate_search(SearchDialog *dialog)
{
    HWND list = GetDlgItem(dialog->window, SEARCH_RESULTS);
    ListView_DeleteAllItems(list);
    for (size_t i = 0; i < dialog->results.count; ++i) {
        LibraryItem *item = &dialog->results.items[i];
        LVITEMW row = {.mask = LVIF_TEXT, .iItem = (int)i, .pszText = item->title};
        ListView_InsertItem(list, &row);
        ListView_SetItemText(list, (int)i, 1, item->original);
        ListView_SetItemText(list, (int)i, 2, *item->start ? item->start : L"未知");
    }
    if (dialog->results.count) ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    wchar_t label[100];
    if (dialog->remote) swprintf(label, ARRAYSIZE(label), L"找到 %zu 部作品", dialog->results.count);
    else if (dialog->local && dialog->results.count)
        swprintf(label, ARRAYSIZE(label), L"Bangumi 暂不可用，找到 %zu 部本地作品", dialog->results.count);
    else wcscpy(label, L"搜索暂不可用。可重试，或手动添加作品。");
    if (dialog->remote && !dialog->results.count) wcscpy(label, L"没有找到匹配作品，可换个名称或手动添加。");
    SetDlgItemTextW(dialog->window, SEARCH_STATUS, label);
    EnableWindow(GetDlgItem(dialog->window, SEARCH_RUN), TRUE);
    EnableWindow(GetDlgItem(dialog->window, IDOK), dialog->results.count > 0);
}

static void search_add(SearchDialog *dialog)
{
    if (dialog->thread) return;
    int selected = ListView_GetNextItem(GetDlgItem(dialog->window, SEARCH_RESULTS), -1, LVNI_SELECTED);
    if (selected < 0 || (size_t)selected >= dialog->results.count) return;
    LibraryItem *item = &dialog->results.items[selected];
    wchar_t today[16];
    library_view_today(today);
    LibraryEdit edit = {.id = item->id, .remote = dialog->remote ? item : NULL, .date = today};
    LibraryResult result = library_write(dialog->database,
        dialog->kind == LIBRARY_BACKLOG ? WORK_ADD_BACKLOG : WORK_ADD_ARCHIVE, &edit);
    if (result == LIBRARY_OK) {
        *dialog->added = *item;
        *item = (LibraryItem){0};
        EndDialog(dialog->window, IDOK);
    } else MessageBoxW(dialog->window, library_result_text(result), L"无法添加作品", MB_OK | MB_ICONWARNING);
}

static INT_PTR CALLBACK search_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    SearchDialog *dialog = (SearchDialog *)GetWindowLongPtrW(window, DWLP_USER);
    if (message == WM_INITDIALOG) {
        dialog = (SearchDialog *)lparam;
        dialog->window = window;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)dialog);
        bool backlog = dialog->kind == LIBRARY_BACKLOG;
        SetWindowTextW(window, backlog ? L"搜索老番 · Bangumi" : L"搜索并加入已看仓库");
        SetDlgItemTextW(window, FORM_INSTRUCTIONS, backlog ? L"找一部想慢慢看的动画" : L"找回看过的故事");
        SetDlgItemTextW(window, SEARCH_STATUS, L"输入名称后搜索，选择结果加入列表。");
        SetDlgItemTextW(window, IDOK, backlog ? L"加入补番列表" : L"加入已看仓库");
        SendDlgItemMessageW(window, SEARCH_QUERY, EM_LIMITTEXT, ARRAYSIZE(dialog->query) - 1, 0);
        SendDlgItemMessageW(window, SEARCH_QUERY, EM_SETCUEBANNER, TRUE, (LPARAM)L"输入作品名称，搜索 Bangumi");
        HWND list = GetDlgItem(window, SEARCH_RESULTS);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const Palette *p = page_palette(dialog->colors.theme);
        ListView_SetBkColor(list, dialog_rgb(p->surface));
        ListView_SetTextBkColor(list, dialog_rgb(p->surface));
        ListView_SetTextColor(list, dialog_rgb(p->text));
        RECT client;
        GetClientRect(list, &client);
        const wchar_t *const labels[] = {L"作品", L"原名", L"首播日期"};
        const int widths[] = {43, 37, 20};
        for (int i = 0; i < 3; ++i) {
            LVCOLUMNW column = {.mask = LVCF_TEXT | LVCF_WIDTH, .pszText = (wchar_t *)labels[i],
                               .cx = (client.right - 20) * widths[i] / 100};
            ListView_InsertColumn(list, i, &column);
        }
        EnableWindow(GetDlgItem(window, IDOK), FALSE);
        SetFocus(GetDlgItem(window, SEARCH_QUERY));
        return FALSE;
    }
    if (!dialog) return FALSE;
    if (message == search_finished && dialog->thread) {
        WaitForSingleObject(dialog->thread, INFINITE);
        CloseHandle(dialog->thread);
        dialog->thread = NULL;
        if (dialog->closing) EndDialog(window, IDCANCEL);
        else {
            library_free_items(&dialog->results);
            dialog->results = dialog->incoming;
            dialog->incoming = (LibraryItems){0};
            populate_search(dialog);
        }
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (!dialog->thread) EndDialog(window, IDCANCEL);
        else {
            dialog->closing = true;
            InterlockedExchange(&dialog->cancel, 1);
            SetDlgItemTextW(window, SEARCH_STATUS, L"正在结束搜索…");
            EnableWindow(GetDlgItem(window, SEARCH_QUERY), FALSE);
        }
        return TRUE;
    }
    if (message == WM_NOTIFY && ((NMHDR *)lparam)->idFrom == SEARCH_RESULTS && ((NMHDR *)lparam)->code == NM_DBLCLK) {
        search_add(dialog);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) { search_add(dialog); return TRUE; }
    if (message == WM_COMMAND && LOWORD(wparam) == SEARCH_RUN) { search_start(dialog); return TRUE; }
    return dialog_color(&dialog->colors, message, wparam);
}

bool dialog_search_work(HWND parent, Theme theme, LibraryKind kind, const wchar_t *database, LibraryItem *added)
{
    SearchDialog dialog = {.kind = kind, .database = database, .added = added};
    dialog_colors_open(&dialog.colors, theme);
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(DIALOG_SEARCH), parent, search_proc, (LPARAM)&dialog);
    library_free_items(&dialog.results);
    library_free_items(&dialog.incoming);
    dialog_colors_close(&dialog.colors);
    return result == IDOK;
}

typedef struct {
    DialogColors colors;
    const wchar_t *title;
    const LibraryLinks *links;
    size_t selected;
    wchar_t date[16];
} SelectDialog;

static void display_links(HWND window, SelectDialog *dialog)
{
    HWND list = GetDlgItem(window, SELECT_LIST);
    SetWindowTextW(window, dialog->title);
    size_t extent = 0;
    for (size_t i = 0; i < dialog->links->count; ++i) {
        const LibraryLink *link = &dialog->links->items[i];
        size_t capacity = wcslen(link->name) + wcslen(link->url) + 12;
        wchar_t *label = malloc(capacity * sizeof *label);
        if (!label) continue;
        swprintf(label, capacity, L"%ls%ls · %ls", link->preferred ? L"★ " : L"", link->name, link->url);
        LRESULT index = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)label);
        if (index >= 0) SendMessageW(list, LB_SETITEMDATA, (WPARAM)index, (LPARAM)i);
        if (capacity > extent) extent = capacity;
        free(label);
    }
    SendMessageW(list, LB_SETHORIZONTALEXTENT, extent * 9, 0);
    SendMessageW(list, LB_SETCURSEL, 0, 0);
}

static INT_PTR CALLBACK select_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    SelectDialog *dialog = (SelectDialog *)GetWindowLongPtrW(window, DWLP_USER);
    if (message == WM_INITDIALOG) {
        dialog = (SelectDialog *)lparam;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)dialog);
        if (dialog->links) display_links(window, dialog);
        else {
            SetWindowTextW(window, L"选择看完日期");
            SYSTEMTIME date;
            if (!library_date(dialog->date, &date) || date.wYear < 1601) GetLocalTime(&date);
            SendDlgItemMessageW(window, SELECT_DATE, DTM_SETFORMATW, 0, (LPARAM)L"yyyy-MM-dd");
            SendDlgItemMessageW(window, SELECT_DATE, DTM_SETSYSTEMTIME, GDT_VALID, (LPARAM)&date);
        }
        return TRUE;
    }
    if (!dialog) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wparam) == IDOK || (LOWORD(wparam) == SELECT_LIST && HIWORD(wparam) == LBN_DBLCLK))) {
        if (dialog->links) {
            LRESULT selected = SendDlgItemMessageW(window, SELECT_LIST, LB_GETCURSEL, 0, 0);
            if (selected == LB_ERR) return TRUE;
            dialog->selected = (size_t)SendDlgItemMessageW(window, SELECT_LIST, LB_GETITEMDATA, (WPARAM)selected, 0);
        } else {
            SYSTEMTIME date;
            if (SendDlgItemMessageW(window, SELECT_DATE, DTM_GETSYSTEMTIME, 0, (LPARAM)&date) != GDT_VALID) return TRUE;
            swprintf(dialog->date, ARRAYSIZE(dialog->date), L"%04u-%02u-%02u", (unsigned)date.wYear,
                (unsigned)date.wMonth, (unsigned)date.wDay);
        }
        EndDialog(window, IDOK);
        return TRUE;
    }
    return dialog_color(&dialog->colors, message, wparam);
}

bool dialog_select_link(HWND parent, Theme theme, const wchar_t *title, const LibraryLinks *links, size_t *selected)
{
    SelectDialog dialog = {.title = title, .links = links};
    if (!links->count) {
        MessageBoxW(parent, L"该作品尚未添加播放地址。", title, MB_OK | MB_ICONINFORMATION);
        return false;
    }
    dialog_colors_open(&dialog.colors, theme);
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(DIALOG_SELECT), parent, select_proc, (LPARAM)&dialog);
    dialog_colors_close(&dialog.colors);
    *selected = dialog.selected;
    return result == IDOK && dialog.selected < links->count;
}

bool dialog_choose_date(HWND parent, Theme theme, const wchar_t *current, wchar_t date[16])
{
    SelectDialog dialog = {0};
    if (current) wcsncpy(dialog.date, current, ARRAYSIZE(dialog.date) - 1);
    dialog_colors_open(&dialog.colors, theme);
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(DIALOG_DATE), parent, select_proc, (LPARAM)&dialog);
    dialog_colors_close(&dialog.colors);
    if (result == IDOK) wcscpy(date, dialog.date);
    return result == IDOK;
}

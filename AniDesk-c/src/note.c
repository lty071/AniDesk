#include "library_dialogs.h"
#include "dialog_ids.h"

#include <commctrl.h>
#include <limits.h>
#include <richedit.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    DialogColors colors;
    const wchar_t *database, *preferences, *id, *title, *initial;
    wchar_t date[16], saved_date[16];
    bool changed, find_open, full_screen;
    LONG_PTR normal_style;
    WINDOWPLACEMENT normal;
    int font;
    RECT layout[8];
} Note;

static void normalize_lines(wchar_t *text)
{
    wchar_t *out = text;
    for (wchar_t *read = text; *read; ++read) {
        if (*read == L'\r') {
            *out++ = L'\n';
            if (read[1] == L'\n') ++read;
        } else *out++ = *read;
    }
    *out = 0;
}

static wchar_t *note_text(HWND text)
{
    int length = GetWindowTextLengthW(text);
    if (length > INT_MAX - 2) return NULL;
    wchar_t *value = malloc(((size_t)length + 1) * sizeof *value);
    if (!value) return NULL;
    value[0] = 0;
    GetWindowTextW(text, value, length + 1);
    normalize_lines(value);
    return value;
}

static bool note_dirty(HWND window, const Note *note)
{
    wchar_t date[16];
    GetDlgItemTextW(window, NOTE_DATE, date, ARRAYSIZE(date));
    return wcscmp(date, note->saved_date) != 0 || SendDlgItemMessageW(window, NOTE_TEXT, EM_GETMODIFY, 0, 0);
}

static void show_status(HWND window, const Note *note)
{
    HWND text = GetDlgItem(window, NOTE_TEXT);
    CHARRANGE selection;
    SendMessageW(text, EM_EXGETSEL, 0, (LPARAM)&selection);
    LRESULT line = SendMessageW(text, EM_EXLINEFROMCHAR, 0, selection.cpMax);
    LRESULT offset = SendMessageW(text, EM_LINEINDEX, (WPARAM)line, 0);
    wchar_t status[168];
    swprintf(status, ARRAYSIZE(status), L"%ls     ·     第 %lld 行，第 %lld 列     ·     %d 字符     ·     Tab 缩进两字 · Ctrl+S 保存",
        note_dirty(window, note) ? L"有未保存的修改" : L"已保存到本地",
        (long long)line + 1, (long long)selection.cpMax - offset + 1, GetWindowTextLengthW(text));
    SetDlgItemTextW(window, NOTE_STATUS, status);
}

static bool note_save(HWND window, Note *note)
{
    wchar_t date[16];
    GetDlgItemTextW(window, NOTE_DATE, date, ARRAYSIZE(date));
    dialog_trim(date);
    wchar_t *text = note_text(GetDlgItem(window, NOTE_TEXT));
    LibraryResult result = text ? library_write(note->database, WORK_SAVE_NOTE,
        &(LibraryEdit){.id = note->id, .date = date, .note = text}) : LIBRARY_DATABASE_ERROR;
    free(text);
    if (result != LIBRARY_OK) {
        MessageBoxW(window, library_result_text(result), L"感想保存失败", MB_OK | MB_ICONWARNING);
        return false;
    }
    wcscpy(note->saved_date, date);
    note->changed = true;
    SetDlgItemTextW(window, NOTE_DATE, date);
    SendDlgItemMessageW(window, NOTE_TEXT, EM_SETMODIFY, FALSE, 0);
    show_status(window, note);
    return true;
}

static void show_fullscreen(HWND window, Note *note)
{
    if (note->full_screen) {
        SetWindowLongPtrW(window, GWL_STYLE, note->normal_style);
        SetWindowPlacement(window, &note->normal);
        SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    } else {
        MONITORINFO display = {.cbSize = sizeof display};
        if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &display)) return;
        note->normal.length = sizeof note->normal;
        if (!GetWindowPlacement(window, &note->normal)) return;
        note->normal_style = GetWindowLongPtrW(window, GWL_STYLE);
        RECT r = display.rcMonitor;
        SetWindowLongPtrW(window, GWL_STYLE, (note->normal_style & ~(WS_CAPTION | WS_THICKFRAME)) | WS_POPUP);
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
    }
    note->full_screen = !note->full_screen;
    SetDlgItemTextW(window, NOTE_FULL, note->full_screen ? L"退出全屏 F11" : L"全屏写作 F11");
}

static void note_font(HWND window, Note *note, bool save)
{
    if (save) {
        int chosen = (int)GetDlgItemInt(window, NOTE_FONT, NULL, FALSE);
        if (chosen < 12 || chosen > 26) chosen = note->font;
        note->font = chosen;
    }
    SetDlgItemInt(window, NOTE_FONT, (UINT)note->font, FALSE);
    const Palette *p = page_palette(note->colors.theme);
    CHARFORMAT2W format = {.cbSize = sizeof format, .dwMask = CFM_COLOR | CFM_FACE | CFM_SIZE,
        .yHeight = note->font * 15, .crTextColor = dialog_rgb(p->text)};
    wcscpy(format.szFaceName, L"Microsoft YaHei UI");
    SendDlgItemMessageW(window, NOTE_TEXT, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&format);
    if (save) {
        wchar_t size[8];
        swprintf(size, ARRAYSIZE(size), L"%d", note->font);
        WritePrivateProfileStringW(L"notes", L"fontSize", size, note->preferences);
    }
}

static void size_note(HWND window, const Note *note)
{
    RECT client;
    GetClientRect(window, &client);
    const int moves[] = {NOTE_FONT_LABEL, NOTE_FONT, NOTE_FULL, NOTE_SAVE, NOTE_DATE_LABEL, NOTE_DATE};
    for (size_t i = 0; i < ARRAYSIZE(moves); ++i) {
        RECT r = note->layout[i];
        SetWindowPos(GetDlgItem(window, moves[i]), NULL, client.right - r.left, r.top,
                     r.right, r.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT text = {12, note->find_open ? 162 : 137, 12, 32};
    MapDialogRect(window, &text);
    int body = client.bottom - text.top - text.bottom;
    SetWindowPos(GetDlgItem(window, NOTE_TEXT), NULL, text.left, text.top, max(1, client.right - 2 * text.left),
                 max(1, body), SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(GetDlgItem(window, NOTE_STATUS), NULL, text.left, max(text.top, client.bottom - text.bottom + 8),
                 max(1, client.right - 2 * text.left), text.bottom - 8, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void find_panel(HWND window, Note *note, bool show)
{
    note->find_open = show;
    for (int id = NOTE_QUERY; id <= NOTE_HIDE_FIND; ++id) ShowWindow(GetDlgItem(window, id), show ? SW_SHOW : SW_HIDE);
    size_note(window, note);
    if (show) {
        SetFocus(GetDlgItem(window, NOTE_QUERY));
        SendDlgItemMessageW(window, NOTE_QUERY, EM_SETSEL, 0, -1);
    } else SetFocus(GetDlgItem(window, NOTE_TEXT));
}

static bool find_next(HWND window, bool previous)
{
    wchar_t query[256];
    GetDlgItemTextW(window, NOTE_QUERY, query, ARRAYSIZE(query));
    if (!*query) return false;
    HWND edit = GetDlgItem(window, NOTE_TEXT);
    CHARRANGE selected;
    SendMessageW(edit, EM_EXGETSEL, 0, (LPARAM)&selected);
    FINDTEXTEXW find = {.chrg = {previous ? selected.cpMin : selected.cpMax, previous ? 0 : -1}, .lpstrText = query};
    WPARAM flags = FR_MATCHCASE | (previous ? 0 : FR_DOWN);
    LRESULT position = SendMessageW(edit, EM_FINDTEXTEXW, flags, (LPARAM)&find);
    if (position < 0) {
        GETTEXTLENGTHEX lengths = {.flags = GTL_NUMCHARS | GTL_PRECISE, .codepage = 1200};
        LRESULT length = SendMessageW(edit, EM_GETTEXTLENGTHEX, (WPARAM)&lengths, 0);
        find.chrg.cpMin = previous ? (LONG)length : 0;
        find.chrg.cpMax = previous ? 0 : -1;
        position = SendMessageW(edit, EM_FINDTEXTEXW, flags, (LPARAM)&find);
    }
    if (position < 0) {
        SetDlgItemTextW(window, NOTE_STATUS, L"未找到匹配文字");
        return false;
    }
    SendMessageW(edit, EM_EXSETSEL, 0, (LPARAM)&find.chrgText);
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
    return true;
}

static void replace_text(HWND window, bool all)
{
    wchar_t query[256], replacement[256];
    GetDlgItemTextW(window, NOTE_QUERY, query, ARRAYSIZE(query));
    GetDlgItemTextW(window, NOTE_REPLACEMENT, replacement, ARRAYSIZE(replacement));
    size_t needle = wcslen(query), final = wcslen(replacement);
    if (!needle) return;
    HWND edit = GetDlgItem(window, NOTE_TEXT);
    if (!all) {
        CHARRANGE selection;
        wchar_t selected[256];
        SendMessageW(edit, EM_EXGETSEL, 0, (LPARAM)&selection);
        selected[0] = 0;
        if (selection.cpMax - selection.cpMin == (LONG)needle)
            SendMessageW(edit, EM_GETSELTEXT, 0, (LPARAM)selected);
        if (wcscmp(query, selected) != 0 && !find_next(window, false)) return;
        SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)replacement);
        find_next(window, false);
        return;
    }
    wchar_t *text = note_text(edit);
    if (!text) return;
    size_t count = 0;
    for (const wchar_t *p = text; (p = wcsstr(p, query)); p += needle) ++count;
    size_t length = wcslen(text);
    if (count && (uint64_t)(length - count * needle) + (uint64_t)count * final < INT_MAX - 2) {
        wchar_t *value = malloc((length - count * needle + count * final + 1) * sizeof *value);
        if (value) {
            const wchar_t *match, *start = text;
            wchar_t *write = value;
            while ((match = wcsstr(start, query)) != NULL) {
                size_t span = (size_t)(match - start);
                wmemcpy(write, start, span);
                write += span;
                wmemcpy(write, replacement, final);
                write += final;
                start = match + needle;
            }
            wcscpy(write, start);
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)value);
            free(value);
        } else count = 0;
    } else count = 0;
    wchar_t label[64];
    swprintf(label, ARRAYSIZE(label), L"已替换 %zu 处 · Ctrl+S 保存", count);
    SetDlgItemTextW(window, NOTE_STATUS, label);
    free(text);
}

static wchar_t *read_utf8_file(const wchar_t *path)
{
    FILE *file = _wfopen(path, L"rb");
    if (!file) return NULL;
    long bytes = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    char *raw = bytes >= 0 && bytes <= 64 * 1024 * 1024 ? malloc((size_t)bytes + 1) : NULL;
    bool ok = raw && fseek(file, 0, SEEK_SET) == 0 && fread(raw, 1, (size_t)bytes, file) == (size_t)bytes;
    fclose(file);
    wchar_t *result = NULL;
    if (ok && !memchr(raw, 0, (size_t)bytes)) {
        raw[bytes] = 0;
        result = storage_wide(raw + (bytes >= 3 && memcmp(raw, "\xef\xbb\xbf", 3) == 0 ? 3 : 0));
    }
    free(raw);
    return result;
}

static void note_file(HWND window, bool exporting)
{
    wchar_t path[PORTABLE_PATH_LENGTH] = L"";
    if (exporting) wcscpy(path, L"感想.txt");
    if (!dialog_file(window, exporting, L"UTF-8 文本\0*.txt\0", L"txt", path, ARRAYSIZE(path))) return;
    HWND edit = GetDlgItem(window, NOTE_TEXT);
    if (!exporting) {
        if (GetWindowTextLengthW(edit) && MessageBoxW(window, L"用文件内容替换当前正文？替换后仍可撤销。",
            L"导入感想", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        wchar_t *text = read_utf8_file(path);
        if (text) {
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)text);
            free(text);
        } else MessageBoxW(window, L"请使用可读的 UTF-8 文本文件。", L"导入失败", MB_OK | MB_ICONWARNING);
    } else {
        wchar_t *text = note_text(edit);
        char *bytes = text ? storage_utf8(text) : NULL;
        bool saved = false;
        FILE *file = bytes ? _wfopen(path, L"wb") : NULL;
        if (file) {
            size_t length = strlen(bytes);
            saved = fwrite("\xef\xbb\xbf", 1, 3, file) == 3 && fwrite(bytes, 1, length, file) == length;
            if (fclose(file) != 0) saved = false;
        }
        if (!saved) MessageBoxW(window, L"无法写入所选的 TXT 文件。", L"导出失败", MB_OK | MB_ICONWARNING);
        free(bytes);
        free(text);
    }
}

static bool note_key(HWND dialog, WPARAM key)
{
    bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (control && key == 'S') SendMessageW(dialog, WM_COMMAND, NOTE_SAVE, 0);
    else if (control && (key == 'F' || key == 'H')) SendMessageW(dialog, WM_COMMAND, NOTE_FIND, 0);
    else if (key == VK_F11) SendMessageW(dialog, WM_COMMAND, NOTE_FULL, 0);
    else if (key == VK_F3) SendMessageW(dialog, WM_COMMAND,
        (GetKeyState(VK_SHIFT) & 0x8000) ? NOTE_PREVIOUS : NOTE_NEXT, 0);
    else return false;
    return true;
}

static LRESULT CALLBACK note_key_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    HWND dialog = (HWND)data;
    int control = GetDlgCtrlID(edit);
    if (message == WM_GETDLGCODE && lparam) {
        const MSG *key = (const MSG *)lparam;
        if ((control == NOTE_TEXT && key->wParam == VK_TAB && !(GetKeyState(VK_CONTROL) & 0x8000)) ||
            (control == NOTE_QUERY && key->wParam == VK_RETURN)) return DLGC_WANTMESSAGE;
    }
    if (message == WM_KEYDOWN && note_key(dialog, wparam)) return 0;
    if (message == WM_KEYDOWN && wparam == VK_RETURN && control == NOTE_QUERY) {
        find_next(dialog, false);
        return 0;
    }
    if (message == WM_CHAR && wparam == L'\t' && control == NOTE_TEXT && !(GetKeyState(VK_CONTROL) & 0x8000)) {
        SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)L"　　");
        return 0;
    }
    if (message == WM_CHAR && (GetKeyState(VK_CONTROL) & 0x8000) && (wparam == 6 || wparam == 8 || wparam == 19))
        return 0;
    return DefSubclassProc(edit, message, wparam, lparam);
}

static void setup_note(HWND window, Note *note)
{
    wchar_t title[300];
    swprintf(title, ARRAYSIZE(title), L"%.270ls · 观后感", note->title);
    SetWindowTextW(window, title);
    SetDlgItemTextW(window, NOTE_TITLE, title);
    SetDlgItemTextW(window, NOTE_DATE, note->date);
    SendDlgItemMessageW(window, NOTE_DATE, EM_LIMITTEXT, 10, 0);
    SendDlgItemMessageW(window, NOTE_FONT, EM_LIMITTEXT, 2, 0);
    HWND edit = GetDlgItem(window, NOTE_TEXT);
    SendMessageW(edit, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO | TM_MULTICODEPAGE, 0);
    SendMessageW(edit, EM_EXLIMITTEXT, 0, INT_MAX - 2);
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, dialog_rgb(page_palette(note->colors.theme)->surface));
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(20, 20));
    SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_CHANGE | ENM_SELCHANGE);
    note_font(window, note, false);
    SetWindowTextW(edit, note->initial ? note->initial : L"");
    SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
    SendMessageW(edit, EM_EMPTYUNDOBUFFER, 0, 0);
    CheckDlgButton(window, NOTE_WRAP, BST_CHECKED);
    SendDlgItemMessageW(window, NOTE_QUERY, EM_SETCUEBANNER, TRUE, (LPARAM)L"查找文字 · Ctrl+F");
    SendDlgItemMessageW(window, NOTE_QUERY, EM_LIMITTEXT, 255, 0);
    SendDlgItemMessageW(window, NOTE_REPLACEMENT, EM_SETCUEBANNER, TRUE, (LPARAM)L"替换为");
    SendDlgItemMessageW(window, NOTE_REPLACEMENT, EM_LIMITTEXT, 255, 0);
    const int moves[] = {NOTE_FONT_LABEL, NOTE_FONT, NOTE_FULL, NOTE_SAVE, NOTE_DATE_LABEL, NOTE_DATE};
    RECT client;
    GetClientRect(window, &client);
    for (size_t i = 0; i < ARRAYSIZE(moves); ++i) {
        RECT r;
        GetWindowRect(GetDlgItem(window, moves[i]), &r);
        MapWindowPoints(NULL, window, (POINT *)&r, 2);
        note->layout[i] = (RECT){client.right - r.left, r.top, r.right - r.left, r.bottom - r.top};
    }
    for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SetWindowSubclass(child, note_key_proc, 1, (DWORD_PTR)window);
    find_panel(window, note, false);
    ShowWindow(window, SW_MAXIMIZE);
    show_status(window, note);
}

static INT_PTR CALLBACK note_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    Note *note = (Note *)GetWindowLongPtrW(window, DWLP_USER);
    if (message == WM_INITDIALOG) {
        note = (Note *)lparam;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)note);
        setup_note(window, note);
        return FALSE;
    }
    if (!note) return FALSE;
    if (message == WM_SIZE) { size_note(window, note); return TRUE; }
    if (message == WM_GETMINMAXINFO) {
        MINMAXINFO *limits = (MINMAXINFO *)lparam;
        RECT minimum = {0, 0, 666, 275};
        MapDialogRect(window, &minimum);
        limits->ptMinTrackSize.x = minimum.right;
        limits->ptMinTrackSize.y = minimum.bottom;
        return TRUE;
    }
    if (message == WM_KEYDOWN && note_key(window, wparam)) return TRUE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (message == WM_COMMAND && note->full_screen) { show_fullscreen(window, note); return TRUE; }
        if (note_dirty(window, note)) {
            int choice = MessageBoxW(window, L"这篇感想有未保存的修改。是否保存后返回？",
                L"保存感想", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (choice == IDCANCEL || (choice == IDYES && !note_save(window, note))) return TRUE;
        }
        EndDialog(window, note->changed ? IDOK : IDCANCEL);
        return TRUE;
    }
    if (message == WM_NOTIFY && ((NMHDR *)lparam)->idFrom == NOTE_TEXT && ((NMHDR *)lparam)->code == EN_SELCHANGE) {
        show_status(window, note);
        return TRUE;
    }
    if (message != WM_COMMAND) return dialog_color(&note->colors, message, wparam);
    HWND edit = GetDlgItem(window, NOTE_TEXT);
    switch (LOWORD(wparam)) {
    case NOTE_SAVE:
    case IDOK: note_save(window, note); break;
    case NOTE_FULL: show_fullscreen(window, note); break;
    case NOTE_FONT: if (HIWORD(wparam) == EN_KILLFOCUS) note_font(window, note, true); break;
    case NOTE_DATE:
    case NOTE_TEXT: if (HIWORD(wparam) == EN_CHANGE) show_status(window, note); break;
    case NOTE_UNDO: SendMessageW(edit, EM_UNDO, 0, 0); break;
    case NOTE_REDO: SendMessageW(edit, EM_REDO, 0, 0); break;
    case NOTE_CUT: SendMessageW(edit, WM_CUT, 0, 0); break;
    case NOTE_COPY: SendMessageW(edit, WM_COPY, 0, 0); break;
    case NOTE_PASTE: SendMessageW(edit, WM_PASTE, 0, 0); break;
    case NOTE_WRAP: SendMessageW(edit, EM_SETTARGETDEVICE, 0, IsDlgButtonChecked(window, NOTE_WRAP) == BST_CHECKED ? 0 : 1); break;
    case NOTE_FIND: find_panel(window, note, true); break;
    case NOTE_HIDE_FIND: find_panel(window, note, false); break;
    case NOTE_NEXT: find_next(window, false); break;
    case NOTE_PREVIOUS: find_next(window, true); break;
    case NOTE_REPLACE: replace_text(window, false); break;
    case NOTE_REPLACE_ALL: replace_text(window, true); break;
    case NOTE_IMPORT: note_file(window, false); break;
    case NOTE_EXPORT: note_file(window, true); break;
    default: return FALSE;
    }
    return TRUE;
}

bool dialog_read_note(HWND parent, Theme theme, const wchar_t *database, const wchar_t *preferences,
                      const LibraryItem *item, const wchar_t *date)
{
    HMODULE editor = LoadLibraryExW(L"Msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!editor) {
        MessageBoxW(parent, L"Windows 文本编辑器组件无法载入。", L"观后感", MB_OK | MB_ICONWARNING);
        return false;
    }
    Note note = {.database = database, .preferences = preferences, .id = item->id, .title = item->title, .initial = item->note};
    note.font = (int)GetPrivateProfileIntW(L"notes", L"fontSize", 14, preferences);
    if (note.font < 12 || note.font > 26) note.font = 14;
    if (library_date(date, NULL)) wcscpy(note.date, date);
    else library_view_today(note.date);
    if (library_date(item->finished, NULL)) wcscpy(note.saved_date, item->finished);
    else wcscpy(note.saved_date, note.date);
    dialog_colors_open(&note.colors, theme);
    INT_PTR result = DialogBoxParamW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(DIALOG_NOTE), parent, note_proc, (LPARAM)&note);
    dialog_colors_close(&note.colors);
    FreeLibrary(editor);
    return result == IDOK;
}

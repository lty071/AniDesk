#include "reminder_window.h"
#include "library_dialogs.h"
#include "dialog_ids.h"

#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>

static const ReminderAppearance defaults = {388, 520, REMINDER_CARDS};
static const wchar_t *const keys[] = {L"cards", L"list", L"cinema"};
static const wchar_t *const labels[] = {L"柔和卡片", L"简洁列表", L"深色放映"};
static const wchar_t preview_class[] = L"AniDesk.C.ReminderPreview";

static bool read_size(const wchar_t *text, int minimum, int maximum, int *value)
{
    if (!*text || text[wcsspn(text, L"0123456789")]) return false;
    long parsed = wcstol(text, NULL, 10);
    if (parsed < minimum || parsed > maximum) return false;
    *value = (int)parsed;
    return true;
}

ReminderAppearance reminder_appearance_read(const wchar_t *preferences)
{
    if (!preferences) return defaults;
    wchar_t text[64];
    GetPrivateProfileStringW(L"overlay", L"appearance", L"", text, ARRAYSIZE(text), preferences);
    wchar_t *width = wcschr(text, L',');
    if (!width) return defaults;
    *width++ = L'\0';
    wchar_t *height = wcschr(width, L',');
    if (!height) return defaults;
    *height++ = L'\0';
    ReminderAppearance appearance = defaults;
    read_size(width, REMINDER_MIN_WIDTH, REMINDER_MAX_WIDTH, &appearance.width);
    read_size(height, REMINDER_MIN_HEIGHT, REMINDER_MAX_HEIGHT, &appearance.height);
    for (int style = 0; style < REMINDER_STYLE_COUNT; ++style) {
        if (wcscmp(text, keys[style]) == 0) appearance.style = (ReminderStyle)style;
    }
    return appearance;
}

bool reminder_appearance_save(const wchar_t *preferences, ReminderAppearance appearance)
{
    if ((unsigned)appearance.style >= REMINDER_STYLE_COUNT || appearance.width < REMINDER_MIN_WIDTH || appearance.width > REMINDER_MAX_WIDTH ||
        appearance.height < REMINDER_MIN_HEIGHT || appearance.height > REMINDER_MAX_HEIGHT) return false;
    wchar_t text[64];
    swprintf(text, ARRAYSIZE(text), L"%ls,%d,%d", keys[appearance.style], appearance.width, appearance.height);
    return WritePrivateProfileStringW(L"overlay", L"appearance", text, preferences) != FALSE;
}

typedef struct {
    DialogColors colors;
    Graphics graphics;
    ReminderAppearance value;
    bool setting_fields;
} AppearanceDialog;

static LRESULT CALLBACK preview_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    AppearanceDialog *dialog = (AppearanceDialog *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (message == WM_ERASEBKGND) return 1;
    if (message != WM_PAINT || !dialog) return DefWindowProcW(window, message, wparam, lparam);
    PAINTSTRUCT paint;
    BeginPaint(window, &paint);
    RECT client;
    GetClientRect(window, &client);
    UINT dpi = GetDpiForWindow(window);
    if (!dpi) dpi = 96;
    Graphics *g = &dialog->graphics;
    if (graphics_window(g, window, (UINT)client.right, (UINT)client.bottom, dpi)) {
        graphics_begin(g);
        float width = client.right * 96.f / dpi, height = client.bottom * 96.f / dpi;
        const Palette *p = page_palette(dialog->colors.theme);
        paint_fill(g, box(0, 0, width, height), p->base);
        reminder_paint_sample(g, dialog->colors.theme, dialog->value, box(10, 10, width - 20, height - 20));
        if (!graphics_end(g)) InvalidateRect(window, NULL, FALSE);
    }
    EndPaint(window, &paint);
    return 0;
}

static bool update_fields(HWND window, AppearanceDialog *dialog)
{
    if (dialog->setting_fields) return false;
    wchar_t width[12] = L"", height[12] = L"";
    GetDlgItemTextW(window, REMINDER_WIDTH_FIELD, width, ARRAYSIZE(width));
    GetDlgItemTextW(window, REMINDER_HEIGHT_FIELD, height, ARRAYSIZE(height));
    LRESULT style = SendDlgItemMessageW(window, REMINDER_STYLE_FIELD, CB_GETCURSEL, 0, 0);
    ReminderAppearance appearance = {0};
    bool valid = style >= 0 && style < REMINDER_STYLE_COUNT &&
        read_size(width, REMINDER_MIN_WIDTH, REMINDER_MAX_WIDTH, &appearance.width) &&
        read_size(height, REMINDER_MIN_HEIGHT, REMINDER_MAX_HEIGHT, &appearance.height);
    EnableWindow(GetDlgItem(window, IDOK), valid);
    SetDlgItemTextW(window, REMINDER_HINT, valid ? L"尺寸按系统缩放显示。悬浮窗会适应所在屏幕的可用区域。" :
        L"请填写范围内的宽度和高度。");
    if (valid) {
        appearance.style = (ReminderStyle)style;
        dialog->value = appearance;
        InvalidateRect(GetDlgItem(window, REMINDER_PREVIEW), NULL, FALSE);
    }
    return valid;
}

static void show_fields(HWND window, AppearanceDialog *dialog, ReminderAppearance appearance)
{
    dialog->setting_fields = true;
    SendDlgItemMessageW(window, REMINDER_STYLE_FIELD, CB_SETCURSEL, (WPARAM)appearance.style, 0);
    SendDlgItemMessageW(window, REMINDER_WIDTH_SPIN, UDM_SETPOS32, 0, appearance.width);
    SendDlgItemMessageW(window, REMINDER_HEIGHT_SPIN, UDM_SETPOS32, 0, appearance.height);
    SetDlgItemInt(window, REMINDER_WIDTH_FIELD, (UINT)appearance.width, FALSE);
    SetDlgItemInt(window, REMINDER_HEIGHT_FIELD, (UINT)appearance.height, FALSE);
    dialog->setting_fields = false;
    update_fields(window, dialog);
}

static INT_PTR CALLBACK appearance_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_INITDIALOG) {
        AppearanceDialog *dialog = (AppearanceDialog *)lparam;
        SetWindowLongPtrW(window, DWLP_USER, (LONG_PTR)dialog);
        SetWindowLongPtrW(GetDlgItem(window, REMINDER_PREVIEW), GWLP_USERDATA, (LONG_PTR)dialog);
        for (int style = 0; style < REMINDER_STYLE_COUNT; ++style)
            SendDlgItemMessageW(window, REMINDER_STYLE_FIELD, CB_ADDSTRING, 0, (LPARAM)labels[style]);
        SendDlgItemMessageW(window, REMINDER_WIDTH_FIELD, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(window, REMINDER_HEIGHT_FIELD, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(window, REMINDER_WIDTH_SPIN, UDM_SETBUDDY, (WPARAM)GetDlgItem(window, REMINDER_WIDTH_FIELD), 0);
        SendDlgItemMessageW(window, REMINDER_HEIGHT_SPIN, UDM_SETBUDDY, (WPARAM)GetDlgItem(window, REMINDER_HEIGHT_FIELD), 0);
        SendDlgItemMessageW(window, REMINDER_WIDTH_SPIN, UDM_SETRANGE32, REMINDER_MIN_WIDTH, REMINDER_MAX_WIDTH);
        SendDlgItemMessageW(window, REMINDER_HEIGHT_SPIN, UDM_SETRANGE32, REMINDER_MIN_HEIGHT, REMINDER_MAX_HEIGHT);
        show_fields(window, dialog, dialog->value);
        return TRUE;
    }
    AppearanceDialog *dialog = (AppearanceDialog *)GetWindowLongPtrW(window, DWLP_USER);
    if (!dialog) return FALSE;
    if (message == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_COMMAND) {
        int id = LOWORD(wparam), event = HIWORD(wparam);
        if (id == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
        if (id == IDOK) {
            if (update_fields(window, dialog)) EndDialog(window, IDOK);
            return TRUE;
        }
        if (id == REMINDER_RESET) { show_fields(window, dialog, defaults); return TRUE; }
        if ((id == REMINDER_STYLE_FIELD && event == CBN_SELCHANGE) ||
            ((id == REMINDER_WIDTH_FIELD || id == REMINDER_HEIGHT_FIELD) && event == EN_CHANGE)) {
            update_fields(window, dialog);
            return TRUE;
        }
    }
    return dialog_color(&dialog->colors, message, wparam);
}

bool reminder_appearance_dialog(HWND parent, Theme theme, ReminderAppearance *appearance)
{
    AppearanceDialog dialog = {.value = *appearance};
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSEXW type = {.cbSize = sizeof type, .lpfnWndProc = preview_proc, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW), .lpszClassName = preview_class};
    if ((!RegisterClassExW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) || !graphics_init(&dialog.graphics, NULL)) return false;
    dialog_colors_open(&dialog.colors, theme);
    INT_PTR result = DialogBoxParamW(instance, MAKEINTRESOURCEW(DIALOG_REMINDER), parent, appearance_proc, (LPARAM)&dialog);
    dialog_colors_close(&dialog.colors);
    graphics_release(&dialog.graphics);
    if (result == IDOK) *appearance = dialog.value;
    return result == IDOK;
}

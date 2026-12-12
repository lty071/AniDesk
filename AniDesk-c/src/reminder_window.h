#ifndef ANIDESK_C_REMINDER_WINDOW_H
#define ANIDESK_C_REMINDER_WINDOW_H

#include "following_page.h"

typedef struct ReminderWindow ReminderWindow;
typedef void (*ReminderOpen)(void *context, const FollowedWork *work, const wchar_t *url, int episode, bool selected_link);

typedef enum { REMINDER_CARDS, REMINDER_LIST, REMINDER_CINEMA, REMINDER_STYLE_COUNT } ReminderStyle;
enum { REMINDER_MIN_WIDTH = 320, REMINDER_MAX_WIDTH = 640, REMINDER_MIN_HEIGHT = 320, REMINDER_MAX_HEIGHT = 880 };
typedef struct {
    int width, height;
    ReminderStyle style;
} ReminderAppearance;

ReminderAppearance reminder_appearance_read(const wchar_t *preferences);
bool reminder_appearance_save(const wchar_t *preferences, ReminderAppearance appearance);
bool reminder_appearance_dialog(HWND parent, Theme theme, ReminderAppearance *appearance);
ReminderWindow *reminder_window_create(const wchar_t *database, const wchar_t *directory, const wchar_t *preferences,
    Theme theme, ReminderAppearance appearance, bool sample, bool enabled, ReminderOpen open, void *context);
void reminder_window_destroy(ReminderWindow *reminder);
void reminder_window_enable(ReminderWindow *reminder, bool enabled);
void reminder_window_show(ReminderWindow *reminder);
void reminder_window_refresh(ReminderWindow *reminder, bool covers_changed);
void reminder_window_playback_result(ReminderWindow *reminder, bool opened, const wchar_t *notice);
void reminder_window_theme(ReminderWindow *reminder, Theme theme);
void reminder_window_apply(ReminderWindow *reminder, ReminderAppearance appearance);
bool reminder_paint_sample(Graphics *graphics, Theme theme, ReminderAppearance appearance, Rect area);
bool reminder_preview(Graphics *graphics, Theme theme, ReminderStyle style, const wchar_t *path);

#endif

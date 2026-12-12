#ifndef ANIDESK_C_FOLLOWING_PAGE_H
#define ANIDESK_C_FOLLOWING_PAGE_H

#include "graphics.h"
#include "schedule.h"
#include "library_view.h"

typedef enum { THEME_SODA, THEME_STARLIGHT, THEME_SAKURA, THEME_COUNT } Theme;
typedef enum { PAGE_SEASON, PAGE_FOLLOWING, PAGE_BACKLOG, PAGE_ARCHIVE, PAGE_SETTINGS } PageSection;

typedef enum {
    ACTION_NONE, ACTION_NAVIGATE, ACTION_CALENDAR, ACTION_LIST,
    ACTION_PREVIOUS, ACTION_NEXT, ACTION_CURRENT, ACTION_DETAIL, ACTION_REFRESH, ACTION_SHOW_REMINDER, ACTION_TOGGLE_REMINDER,
    ACTION_REMINDER_APPEARANCE,
    ACTION_AIRING, ACTION_WORK, ACTION_LINK_MENU, ACTION_LINK_OPTION, ACTION_MANAGE_FOLLOW_LINKS, ACTION_PLAY, ACTION_RESUME,
    ACTION_ARCHIVE_FOLLOWING, ACTION_UNFOLLOW_WORK,
    ACTION_THEME, ACTION_APPLY_THEME, ACTION_REVERT_THEME, ACTION_RESET_THEME,
    ACTION_BACKUP_IMPORT, ACTION_BACKUP_EXPORT, ACTION_DATA_OPEN, ACTION_DATA_MOVE,
    ACTION_LIBRARY_SELECT, ACTION_LIBRARY_ACTIVATE, ACTION_LIBRARY_LIST, ACTION_LIBRARY_REFRESH,
    ACTION_LIBRARY_SEASON, ACTION_LIBRARY_FIELD, ACTION_LIBRARY_STEP, ACTION_LIBRARY_CLEAR,
    ACTION_LIBRARY_SEARCH, ACTION_LIBRARY_MANUAL, ACTION_LIBRARY_CONNECT, ACTION_LIBRARY_DATE,
    ACTION_LIBRARY_TOGGLE_FOLLOW, ACTION_LIBRARY_PROGRESS, ACTION_LIBRARY_NEXT_EPISODE, ACTION_LIBRARY_RESUME,
    ACTION_LIBRARY_OPEN_LINK, ACTION_LIBRARY_LINKS, ACTION_LIBRARY_FINISH, ACTION_LIBRARY_REMOVE,
    ACTION_LIBRARY_SAVE_DATE, ACTION_LIBRARY_SAVE_RATING, ACTION_LIBRARY_NOTE, ACTION_LIBRARY_RESTORE,
    ACTION_SCROLL_X, ACTION_SCROLL_Y, ACTION_SCROLL_DETAIL
} PageAction;

typedef struct {
    Rect area;
    PageAction action;
    size_t index;
} PageHit;

typedef struct {
    Day today;
    Day monday;
    bool tracking_this_week;
    Theme theme;
    Theme saved_theme;
    PageSection section;
    bool show_list;
    int detail_preference;
    bool detail_visible;
    bool sample;
    bool busy;
    bool reminder_enabled;
    ScheduleStatus status;
    Following following;
    LibraryView library;
    size_t work;
    size_t airing;
    size_t link;
    bool link_menu;
    size_t link_offset;
    size_t link_rows;
    const wchar_t *notice;
    float mouse_x;
    float mouse_y;
    int focus;
    float width;
    float height;
    float scroll_x;
    float scroll_y;
    float detail_scroll;
    float max_x;
    float max_y;
    float max_detail;
    Rect board;
    Rect detail;
    Rect horizontal_track;
    Rect vertical_track;
    Rect detail_track;
    Rect link_field;
    PageHit hits[192];
    size_t hit_count;
} FollowingPage;

const wchar_t *theme_key(Theme theme);
bool parse_theme(const wchar_t *key, Theme *theme);
void page_init(FollowingPage *page, Day today, Theme theme, bool sample);
void page_reload(FollowingPage *page, const wchar_t *database, bool refresh_notice);
void page_show_week(FollowingPage *page, const wchar_t *database, Day monday, bool tracking);
void page_select_work(FollowingPage *page, size_t work, size_t airing);
const FollowedWork *page_selected_work(const FollowingPage *page);
void page_render(FollowingPage *page, Graphics *graphics, float width, float height);
PageHit page_hit_at(const FollowingPage *page, float x, float y);
void page_scroll(FollowingPage *page, float x, float y, float amount, bool horizontal);
void page_scroll_track(FollowingPage *page, PageAction action, float x, float y);
bool page_library_kind(PageSection section, LibraryKind *kind);

#endif

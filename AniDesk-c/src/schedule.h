#ifndef ANIDESK_C_SCHEDULE_H
#define ANIDESK_C_SCHEDULE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include <wchar.h>
#include <windows.h>

typedef struct {
    wchar_t time[6];
    wchar_t *title;
    wchar_t *playback_url;
    int episode;
    int manual;
    int estimated;
} Update;

typedef struct {
    Update *items;
    size_t count;
} UpdateList;

typedef enum {
    SCHEDULE_OK,
    SCHEDULE_MISSING,
    SCHEDULE_UNREADABLE
} ScheduleStatus;

/* Calendar days are counted from Monday, January 1, 1601, in local calendar order. */
typedef int64_t Day;

typedef struct {
    wchar_t *name;
    wchar_t *url;
    bool preferred;
} PlaybackLink;

typedef struct {
    wchar_t *id;
    wchar_t *title;
    wchar_t *summary;
    wchar_t cover_key[72];
    unsigned art;
    bool embedded_cover;
    bool matched;
    wchar_t next_time[23];
    int weekday;
    PlaybackLink *links;
    size_t link_count;
    size_t link_capacity;
    wchar_t *resume_url;
    int resume_episode;
    int watched_episode;
    int position_seconds;
    bool completed;
} FollowedWork;

typedef struct {
    size_t work;
    Day day;
    wchar_t time[6];
    int episode;
    bool manual;
    bool estimated;
    bool aired;
    bool pending;
} Airing;

typedef struct {
    FollowedWork *works;
    size_t work_count;
    Airing *airings;
    size_t airing_count;
} Following;

ScheduleStatus load_updates(const wchar_t *snapshot, const char *local_day, UpdateList *result);
void free_updates(UpdateList *updates);
ScheduleStatus load_following(const wchar_t *snapshot, Day monday, Following *following);
bool sample_following(Day monday, Day current, Following *following);
void free_following(Following *following);

Day calendar_day(SYSTEMTIME date);
Day calendar_today(void);
Day calendar_monday(Day day);
SYSTEMTIME calendar_parts(Day day);

#endif

#ifndef ANIDESK_C_PLAYER_UI_H
#define ANIDESK_C_PLAYER_UI_H

#include "following_page.h"

typedef enum {
    PLAYER_NONE, PLAYER_BACK, PLAYER_EPISODES, PLAYER_PAGE, PLAYER_EXTERNAL, PLAYER_RUNTIME, PLAYER_TIMELINE,
    PLAYER_PLAY, PLAYER_PREVIOUS, PLAYER_NEXT, PLAYER_REWIND, PLAYER_FORWARD, PLAYER_MUTE, PLAYER_VOLUME,
    PLAYER_FULLSCREEN, PLAYER_EPISODES_BACK, PLAYER_EPISODES_FORWARD, PLAYER_EPISODE_FIRST,
    PLAYER_CONTROL_COUNT = PLAYER_EPISODE_FIRST + 48
} PlayerAction;

typedef struct {
    int number;
    wchar_t suffix[7];
} PlayerEpisode;

typedef struct {
    Theme theme;
    const wchar_t *title;
    wchar_t status[180];
    bool page, page_available, runtime_needed, has_media, paused, muted, fullscreen;
    bool episodes_open;
    int episode, episode_count, episode_anchor, episode_start, episode_page_size;
    const PlayerEpisode *episodes;
    unsigned preview_image;
    double elapsed, duration, buffered, volume;
    PlayerAction hover, focus, pressed;
    Rect video, transport, episode_panel, control[PLAYER_CONTROL_COUNT];
} PlayerUi;

void player_ui_layout(PlayerUi *ui, float width, float height);
void player_ui_render(PlayerUi *ui, Graphics *graphics, float width, float height);
void player_ui_render_transport(const PlayerUi *ui, Graphics *graphics);
PlayerAction player_ui_hit(const PlayerUi *ui, float x, float y);
bool player_ui_enabled(const PlayerUi *ui, PlayerAction action);
int player_ui_adjacent(const PlayerUi *ui, int direction);
double player_ui_ratio(Rect area, float x);

#endif

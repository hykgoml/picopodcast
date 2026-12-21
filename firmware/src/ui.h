// The player's screens and buttons. Knows nothing about the hardware.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { KEY_A, KEY_B, KEY_X, KEY_Y, KEY_LOUDER, KEY_QUIETER, KEYS } ui_key_t;

typedef struct {
    const char *title;
    const char *date; // such as "Dec 11"; may be empty
    uint32_t length_s, position_s;
    bool finished;
} ui_episode_t;

typedef struct {
    bool loaded; // false if nothing has been chosen yet
    int show, episode;
    bool playing;
    uint32_t position_ms, length_ms;
    int volume;
} ui_playing_t;

typedef enum { EARBUDS_OFF, EARBUDS_SEARCHING, EARBUDS_CONNECTING, EARBUDS_PAIRING, EARBUDS_CONNECTED } ui_earbuds_state_t;

typedef enum {
    SET_SKIP_BACK, SET_SKIP_FORWARD, SET_MAX_VOLUME, SET_BRIGHTNESS, SET_SCREEN_OFF, SET_AUTOPLAY, SET_SLEEP,
    SET_LIGHT, // 0 off, 1 low, 2 high
    SETTINGS
} ui_setting_t;

// What the screens need from the rest of the player. Actions that can fail return
// a short message to show, or NULL.
typedef struct {
    const char *(*card_note)(void); // why there are no podcasts, or NULL
    int (*show_count)(void);
    const char *(*show_title)(int show);
    int (*episode_count)(int show);
    ui_episode_t (*episode)(int show, int episode);

    ui_playing_t (*playing)(void);
    const char *(*play)(int show, int episode); // from where it was left
    const char *(*toggle)(void);
    void (*skip)(int32_t ms);
    void (*set_volume)(int percent);

    ui_earbuds_state_t (*earbuds_state)(void);
    int (*paired_count)(void);
    const char *(*paired_name)(int index);
    bool (*paired_connected)(int index);
    void (*connect)(int index);
    void (*disconnect)(void);
    void (*forget)(int index); // -1 means all
    void (*search)(void);
    void (*stop_search)(void);
    int (*found_count)(void);
    const char *(*found_name)(int index);
    int (*found_signal)(int index); // dBm
    void (*pair)(int index);
    const char *(*test_sound)(void);

    void (*setting_changed)(ui_setting_t setting);
} ui_host_t;

void ui_start(const ui_host_t *host, uint32_t now_ms);
void ui_key(ui_key_t key, bool down, uint32_t now_ms);
// Call often. Returns true if the picture in gfx_screen changed.
bool ui_update(uint32_t now_ms);
void ui_library_changed(void); // what the lists show was replaced
void ui_say(const char *text); // shows a short message
void ui_pair(void);            // opens pairing and starts searching
bool ui_awake(void); // whether the screen should be lit

int ui_setting(ui_setting_t setting);
void ui_load_setting(ui_setting_t setting, int value); // ignored unless it is one of the choices

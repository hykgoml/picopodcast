// The player's screens and buttons. Knows nothing about the hardware.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "spectrum.h"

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
    int book;       // -1 if it is a podcast
    bool book_over; // it has just been played to its end
} ui_playing_t;

typedef struct {
    const char *title, *author, *series, *number; // the last three may be empty
    uint32_t length_s, position_s;
    bool finished;
} ui_book_t;

typedef struct {
    const char *title;
    uint32_t start_ms, length_ms;
} ui_chapter_t;

#define COVER_SIZE 136
#define SLEEP_CHAPTER 1 // a choice of SET_SLEEP: at the end of the chapter

typedef enum { EARBUDS_OFF, EARBUDS_SEARCHING, EARBUDS_CONNECTING, EARBUDS_PAIRING, EARBUDS_CONNECTED } ui_earbuds_state_t;

typedef enum {
    SET_SKIP_BACK, SET_SKIP_FORWARD, SET_MAX_VOLUME, SET_BRIGHTNESS, SET_SCREEN_OFF, SET_AUTOPLAY, SET_SLEEP,
    SET_LIGHT, // 0 off, 1 low, 2 high
    SET_BARS,
    SET_SCREEN_PLAYING, // the screen while something plays: 0 stays on, 1 dims, 2 turns off
    SETTINGS
} ui_setting_t;

typedef struct {
    bool on;   // the Mac has the card, or is about to
    bool seen; // it has looked at it
    uint32_t written_kb;
} ui_mac_t;

typedef struct {
    const char *card_note; // why there is no card to describe, or NULL
    uint32_t card_mb, free_mb; // millions of bytes
    int counted;               // percent of the card looked at; free_mb is right at 100
    int episodes, books;
    uint32_t memory, gaps, on_s; // free bytes, times the sound ran out, seconds since it started
    const char *built;           // "Dec 25 2026 14:02:33"
} ui_info_t;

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
    void (*bars)(bars_t *bars); // how the sound looks right now
    bool (*starting)(void); // whether the card has yet to be looked at
    const char *(*mac_start)(void); // lets the Mac use the card over USB
    ui_mac_t (*mac)(void);
    void (*mac_stop)(void);

    const char *(*books_note)(void); // why there are no books, or NULL
    int (*book_count)(void);
    ui_book_t (*book)(int index); // in order, with the books of a series together
    const char *(*play_book)(int index, int chapter); // chapter -1 is from where it was left
    // Chapters and covers are read when first asked for; until then there are none
    int (*chapter_count)(int book);
    ui_chapter_t (*chapter)(int book, int number);
    int (*chapter_now)(int book); // the one its place is in
    void (*step_chapter)(int step); // of the book that is loaded
    const uint16_t *(*cover)(int book); // COVER_SIZE each way, or NULL
    ui_info_t (*info)(void); // the first call starts counting the free space
} ui_host_t;

void ui_start(const ui_host_t *host, uint32_t now_ms);
void ui_splash(void); // after ui_start: shows the logo, reels turning, while the player gets ready
void ui_key(ui_key_t key, bool down, uint32_t now_ms);
// Call often. Returns true if the picture in gfx_screen changed.
bool ui_update(uint32_t now_ms);
void ui_library_changed(void); // what the lists show was replaced
void ui_say(const char *text); // shows a short message
void ui_pair(void);            // opens pairing and starts searching
bool ui_awake(void); // whether the screen should be lit
int ui_brightness(void); // percent, 0 when dark

int ui_setting(ui_setting_t setting);
void ui_load_setting(ui_setting_t setting, int value); // ignored unless it is one of the choices

// Stands in for the real player, so the screens can be tried on the Mac.
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "ui.h"

#define COUNT(a) ((int)(sizeof(a) / sizeof *(a)))

static const char *const shows[] = {
    "Fresh Air", "Hidden Brain", "No Such Thing As A Fish", "Ologies", "Radiolab", "Café Öğleden – “Señal”",
    "Science Friday", "Serial", "Stuff You Missed in History Class", "This American Life", "Wait Wait... Don't Tell Me!",
    "Show 12", "Show 13", "Show 14", "Show 15", "Show 16", "Show 17", "Show 18", "Show 19", "Show 20",
    "Show 21", "Show 22", "Show 23", "Show 24", "Show 25", "Show 26", "Show 27", "An empty show"};
static ui_episode_t episodes[] = {
    {"The Flight Before Christmas", "Dec 11", 2500, 1052, false},
    {"Terrestrials: The Dark", "Dec 12", 1860, 0, false},
    {"The Almost Perfect Match", "Dec 4", 1700, 0, true}};

static ui_playing_t now_playing = {.volume = 70, .book = -1};
static ui_earbuds_state_t state = EARBUDS_CONNECTED;
static int paired = 1, found;
static uint32_t timer;
int fake_skips, fake_changes, fake_forgotten = -2;

static const char *card_note(void) { return NULL; }
static int show_count(void) { return COUNT(shows); }
static const char *show_title(int i) { return shows[i]; }
static int episode_count(int i) { return i == 3 ? 2 : i == COUNT(shows) - 1 ? 0 : 3; }
static ui_episode_t episode(int show, int i) { (void)show; return episodes[i]; }
static ui_playing_t playing(void) { return now_playing; }

static const char *toggle(void) {
    if (!now_playing.playing && state != EARBUDS_CONNECTED) return "No earbuds";
    now_playing.playing = !now_playing.playing;
    return NULL;
}
static const char *play(int show, int i) {
    if (!now_playing.loaded || now_playing.show != show || now_playing.episode != i) {
        now_playing.loaded = true;
        now_playing.book = -1;
        now_playing.book_over = false;
        now_playing.show = show;
        now_playing.episode = i;
        now_playing.position_ms = episodes[i].finished ? 0 : episodes[i].position_s * 1000;
        now_playing.length_ms = episodes[i].length_s * 1000;
        now_playing.playing = false;
    }
    return now_playing.playing ? NULL : toggle();
}
static void skip(int32_t ms) {
    int64_t to = (int64_t)now_playing.position_ms + ms;
    now_playing.position_ms = to < 0 ? 0 : to > now_playing.length_ms ? now_playing.length_ms : (uint32_t)to;
    fake_skips++;
}
static void set_volume(int volume) { now_playing.volume = volume; }

static ui_earbuds_state_t earbuds_state(void) { return state; }
static int paired_count(void) { return paired; }
static const char *paired_name(int i) { return i ? "Kitchen speaker" : "EarFun Free 2S"; }
static bool paired_connected(int i) { return i == 0 && state == EARBUDS_CONNECTED; }
static void connect(int i) { (void)i; state = EARBUDS_CONNECTING; timer = 0; }
static void disconnect(void) { state = EARBUDS_OFF; now_playing.playing = false; }
static void forget(int i) { fake_forgotten = i; disconnect(); paired = 0; }
static void search(void) { disconnect(); state = EARBUDS_SEARCHING; found = 0; timer = 0; }
static void stop_search(void) { state = EARBUDS_OFF; }
static int found_count(void) { return found; }
static const char *found_name(int i) { return i ? "Living room speaker" : "EarFun Free 2S"; }
static int found_signal(int i) { return i ? -80 : -50; }
static void pair(int i) { (void)i; state = EARBUDS_PAIRING; timer = 0; }
static const char *test_sound(void) { return state == EARBUDS_CONNECTED ? "Playing a test" : "No earbuds"; }
static void setting_changed(ui_setting_t setting) { (void)setting; fake_changes++; }

static void bars(bars_t *to) { // made up, but the same for the same place
    for (int b = 0; b < BARS; b++) {
        uint32_t beat = now_playing.position_ms / 120 + (uint32_t)b * 7;
        int level = now_playing.playing ? 2 + (int)(beat * beat % 7) + (b > 2 && b < 7) - (b > 11) : 0;
        to->level[b] = (uint8_t)level;
        to->peak[b] = (uint8_t)(level ? level + 1 + b % 2 : 0);
    }
}

static uint32_t card_read_at;
static bool starting(void) { return timer < card_read_at; }

static ui_book_t books[] = {
    {"A Short Walk", "Jo Writer", "", "", 20000, 5000, false},
    {"The First Door", "Ann Author", "The Long Corridor of Many Doors", "1", 48600, 0, true},
    {"The Second Door and What Was Found Behind It", "Ann Author", "The Long Corridor of Many Doors", "2", 97200, 41230, false},
    {"The Third Door", "Ann Author", "The Long Corridor of Many Doors", "3", 90000, 0, false},
    {"Zebra", "Zed", "", "", 9000, 0, false}};
static bool files_read = true;
static const char *books_note(void) { return NULL; }
static int book_count(void) { return COUNT(books); }
static ui_book_t book(int i) {
    if (i == now_playing.book) books[i].position_s = now_playing.position_ms / 1000;
    return books[i];
}
static int chapter_count(int i) { (void)i; return files_read ? 30 : 0; }
static ui_chapter_t chapter(int i, int number) {
    static char title[40];
    snprintf(title, sizeof title, number == 0 ? "Prologue" : number == 5 ? "Chapter 5: The Longest Name of All" : "Chapter %d", number);
    uint32_t each = books[i].length_s * 1000 / 30;
    return (ui_chapter_t){title, each * (uint32_t)number, each};
}
static int chapter_now(int i) { return (int)(book(i).position_s / (books[i].length_s / 30)); }
static const char *play_book(int i, int number) {
    now_playing.playing = false;
    if (number >= 0 || now_playing.book != i)
        now_playing.position_ms = number >= 0 ? chapter(i, number).start_ms : books[i].finished ? 0 : books[i].position_s * 1000;
    now_playing.loaded = true;
    now_playing.book = i;
    now_playing.book_over = books[i].finished = false;
    now_playing.length_ms = books[i].length_s * 1000;
    return toggle();
}
static void step_chapter(int step) {
    now_playing.position_ms = chapter(now_playing.book, chapter_now(now_playing.book) + step).start_ms;
}
static const uint16_t *cover(int i) { // made up
    static uint16_t picture[COVER_SIZE * COVER_SIZE];
    for (int y = 0; y < COVER_SIZE; y++)
        for (int x = 0; x < COVER_SIZE; x++)
            picture[y * COVER_SIZE + x] = (x - 68) * (x - 68) + (y - 68) * (y - 68) < 45 * 45 ? 0xFE60 : (uint16_t)(((x + y) / 17 + i) % 2 ? 0x8010 : 0x3808);
    return files_read ? picture : NULL;
}
void fake_files(bool read) { files_read = read; }
void fake_book_over(void) { now_playing.book_over = true; now_playing.playing = false; books[now_playing.book].finished = true; now_playing.position_ms = 0; }

static ui_info_t about = {NULL, 31268, 24140, 100, 109, 8, 48405, 0, 8040, "Dec 25 2026 14:02:33"};
static ui_info_t info(void) { return about; }
void fake_counted(int percent) { about.counted = percent; }

static ui_mac_t with_mac;
static const char *mac_start(void) { with_mac = (ui_mac_t){true, false, 0}; return NULL; }
static ui_mac_t mac(void) { return with_mac; }
static void mac_stop(void) { with_mac.on = false; }
void fake_mac(bool on, bool seen, uint32_t kb) { with_mac = (ui_mac_t){on, seen, kb}; }

static const ui_host_t host = {
    card_note, show_count, show_title, episode_count, episode, playing, play, toggle, skip, set_volume,
    earbuds_state, paired_count, paired_name, paired_connected, connect, disconnect, forget,
    search, stop_search, found_count, found_name, found_signal, pair, test_sound, setting_changed, bars, starting, mac_start, mac, mac_stop,
    books_note, book_count, book, play_book, chapter_count, chapter, chapter_now, step_chapter, cover, info};

int fake_volume(void) { return now_playing.volume; }
void fake_start(uint32_t now) { ui_start(&host, now); }
void fake_splash(uint32_t card_ms) { card_read_at = timer + card_ms; ui_splash(); }
void fake_position(uint32_t ms, uint32_t length) { now_playing.position_ms = ms; now_playing.length_ms = length; }

void fake_pass(uint32_t ms) { // let time go by
    timer += ms;
    if (now_playing.playing) {
        now_playing.position_ms += ms;
        if (now_playing.position_ms >= now_playing.length_ms) {
            now_playing.position_ms = now_playing.length_ms;
            now_playing.playing = false;
        }
    }
    if (state == EARBUDS_SEARCHING) {
        found = timer > 4000 ? 2 : timer > 2000 ? 1 : 0;
        if (timer > 10000) state = EARBUDS_OFF;
    }
    if (state == EARBUDS_CONNECTING && timer > 2000) state = EARBUDS_CONNECTED;
    if (state == EARBUDS_PAIRING && timer > 3000) { state = EARBUDS_CONNECTED; paired = 1; }
}

void fake_toggle(void) { toggle(); }

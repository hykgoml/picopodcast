// The podcast card: what is on it, where each episode was left, and the settings.
// Its files are described in docs/superpowers/specs/2026-12-15-podcast-sync-tui-design.md,
// and those for books in 2026-12-25-audiobooks-design.md.
//
// Functions marked "slow" use the card. Only one core may call them, and the library
// must not be read elsewhere while card_load runs.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CARD_SHOWS 200
#define CARD_EPISODES 1000
#define CARD_BOOKS 200
#define CARD_CHAPTERS 300 // in one book; any more play as part of the last
#define CARD_COVER 136     // pixels each way
#define CARD_TEXT 65536    // shared by everything
#define CARD_SETTINGS 10 // in the order of ui_setting_t

typedef enum {
    CARD_NONE,        // no card, or it stopped answering
    CARD_UNREADABLE,  // not FAT32
    CARD_EMPTY,       // no podcasts have been copied to it
    CARD_DAMAGED,     // library.json is broken
    CARD_VERSION,     // made by a different version of the Mac app
    CARD_READY,       // there is something to play
} card_state_t;

typedef struct {
    uint32_t title; // offset in text
    uint16_t first, count;
} card_show_t;

typedef struct {
    uint64_t id;
    uint32_t title;   // offset in text
    uint32_t path_at; // where its path is in library.json
    uint32_t length_s;
    uint32_t position_s;
    uint16_t year; // 0 if not known
    uint8_t month, day;
    bool finished;
} card_episode_t;

typedef struct {
    uint64_t id;
    uint32_t title, author, series; // offsets in text; books of one series share theirs, and 0 is none
    uint32_t path_at; // where its path is in books.json
    uint32_t length_s, position_s;
    uint32_t mac_position_s; // the place the Mac gave it
    uint32_t mark;           // the Mac raises this when it changes the place
    char number[8];          // in the series, such as "6" or "2.5"; may be empty
    bool finished, mac_finished;
} card_book_t;

typedef struct {
    int count; // at least 1 once loaded
    struct {
        uint32_t start_ms;
        char title[40];
    } list[CARD_CHAPTERS];
} card_chapters_t;

// How reading the list of podcasts or of books went
typedef enum { LIST_ABSENT, LIST_DAMAGED, LIST_VERSION, LIST_READY } card_list_t;

enum { REQUEST_PAIR, REQUEST_FORGET, REQUEST_CLEAR, REQUESTS };

typedef struct {
    int show_count, episode_count;
    bool cut_short; // more episodes than fit
    card_show_t shows[CARD_SHOWS];
    card_episode_t episodes[CARD_EPISODES];
    int book_count;
    card_book_t books[CARD_BOOKS];
    card_list_t podcasts_list, books_list;
    // If a list cannot be read, places in what was on it are kept in the arrays above
    int kept_episodes, kept_books;
    uint32_t books_cleared; // the clear request that the Mac's places in books follow
    char text[CARD_TEXT];
    uint32_t text_used;
    uint64_t current;  // the episode last played, or 0
    uint32_t cleared;  // the last request to clear positions that was carried out
    bool keep_progress; // progress.json belongs to a newer version: leave it alone

    uint32_t requests[REQUESTS]; // from settings.json
    int from_mac[CARD_SETTINGS]; // from settings.json; -1 if absent
    int seen[CARD_SETTINGS];     // from_mac when the player last saved; -1 if absent
    int own[CARD_SETTINGS];      // what the player last used; -1 if absent
    int volume;                  // -1 if absent
} card_library_t;

extern card_library_t card;

card_state_t card_load(void);    // slow
bool card_here(void);            // slow, but quick when all is well
bool card_save_progress(void);   // slow
bool card_save_player(const char *json); // slow
// Works out the free space a piece at a time, as reading the whole file table takes seconds.
// Call until counted is total, both in clusters; card_load starts it again.
typedef struct {
    uint32_t total, counted, free;
    uint32_t cluster_bytes;
} card_space_t;
extern card_space_t card_space;
bool card_count_space(void);     // about 20 ms; false if the card failed
// Opens an episode for reading and returns its size, or 0.
uint32_t card_open(int episode); // slow
uint32_t card_open_book(int book); // slow
size_t card_read(void *context, uint32_t offset, uint8_t *to, size_t len); // slow

bool card_read_chapters(int book, card_chapters_t *to); // slow; a book without any gets one
bool card_read_cover(int book, uint16_t to[CARD_COVER * CARD_COVER]); // slow; false if there is none

// Writes player.json's contents. Returns false if it does not fit.
typedef struct {
    const char *name;
    bool working;
} card_headphones_t;
bool card_player_json(char *to, size_t size, const card_headphones_t *headphones, int count,
                      const uint32_t handled[REQUESTS], const int settings[CARD_SETTINGS], int volume);

#include "ui.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "gfx.h"
#include "logo.h"

#define LIT RGB(0x58fbf2)
#define DIM RGB(0x2c9a98)
#define HOT RGB(0xff8a3c)
#define UNLIT RGB(0x0b2428)
#define HOT_UNLIT RGB(0x2a1408)
#define DARK RGB(0x040a0b)

#define HOLD_MS 500      // before X or Y becomes volume
#define REPEAT_WAIT 400  // before a held button repeats in lists
#define REPEAT_MS 120
#define VOLUME_SHOWN_MS 1500
#define MESSAGE_MS 2500
#define SCROLL_WAIT 1200 // before a long title moves
#define SCROLL_MS 250
#define BARS_MS 40
#define SPLASH_MS 2500      // at least this long,
#define SPLASH_MOST_MS 6000 // and longer if the card is slow
#define SAVE_POWER_MS 30000 // after the last button press, if the screen is to dim or go dark while playing
#define DIM_PERCENT 10
#define DARK_MS (20 * 60000) // without a button press; before that the logo is shown

typedef enum { HOME, SHOWS, EPISODES, PLAYING, EARBUDS, DEVICE, FORGET, PAIRING, OPTIONS, MAC, INFO,
               SHELVES, BOOKS, BOOK, CHAPTERS, RESTART, SCREENS } screen_t;

static const ui_host_t *host;
static screen_t screen;
static int selected[SCREENS], first[SCREENS];
static int show, device; // device -1 means all
static int shelf, book;  // the series, and the book, being looked at
static screen_t playing_from;
static uint32_t last_key; // unlike last_press, playing does not count
static bool dimmed;
static uint32_t now, last_press, selected_at, volume_until, message_until;
static char message[27];
static uint32_t stop_until; // pressing B again before then takes the card back from the Mac
static bool find_chapter; // once the chapters have been read
static bool awake, dirty, skip_release, was_pairing;
static bool splash, resting; // the logo is shown instead of the screen
static uint32_t logo_at;     // since when
static bars_t bars;

static struct {
    bool down, held;
    uint32_t since, repeat;
} keys[KEYS];

// Settings. The choices match mac/src/podsync/settings.py.

static const struct {
    const char *label, *unit, *zero;
    int choices[10], count;
} settings[SETTINGS] = {
    [SET_SKIP_BACK] = {"Skip back", "s", NULL, {5, 10, 15, 30, 60}, 5},
    [SET_SKIP_FORWARD] = {"Skip forward", "s", NULL, {10, 15, 30, 45, 60, 90}, 6},
    [SET_MAX_VOLUME] = {"Max volume", "%", NULL, {20, 30, 40, 50, 60, 70, 80, 90, 100}, 9},
    [SET_BRIGHTNESS] = {"Brightness", "%", NULL, {10, 25, 50, 75, 100}, 5},
    [SET_SCREEN_OFF] = {"Logo after", "s", "Never", {10, 15, 30, 60, 120, 0}, 6},
    [SET_AUTOPLAY] = {"Autoplay", NULL, "Off", {0, 1}, 2},
    [SET_SLEEP] = {"Sleep timer", "m", "Off", {0, SLEEP_CHAPTER, 15, 30, 45, 60, 90}, 7},
    [SET_LIGHT] = {"Status light", NULL, "Off", {0, 1, 2}, 3},
    [SET_BARS] = {"Sound bars", NULL, "Off", {0, 1}, 2},
    [SET_SCREEN_PLAYING] = {"Playing screen", NULL, "On", {0, 1, 2}, 3},
};
static int values[SETTINGS] = {15, 30, 80, 75, 60, 1, 0, 1, 1, 0};

int ui_setting(ui_setting_t setting) { return values[setting]; }

static int choice(ui_setting_t setting) {
    for (int i = 0; i < settings[setting].count; i++)
        if (settings[setting].choices[i] == values[setting]) return i;
    return 0;
}

void ui_load_setting(ui_setting_t setting, int value) {
    for (int i = 0; i < settings[setting].count; i++)
        if (settings[setting].choices[i] == value) values[setting] = value;
    dirty = true;
}

static void change_setting(ui_setting_t setting) {
    values[setting] = settings[setting].choices[(choice(setting) + 1) % settings[setting].count];
    host->setting_changed(setting);
    if (setting == SET_MAX_VOLUME && host->playing().volume > values[setting]) host->set_volume(values[setting]);
}

static void setting_text(ui_setting_t setting, char *to, size_t size) {
    int value = values[setting];
    if (value == 0 && settings[setting].zero) snprintf(to, size, "%s", settings[setting].zero);
    else if (setting == SET_SLEEP && value == SLEEP_CHAPTER) snprintf(to, size, "Chapter");
    else if (setting == SET_LIGHT) snprintf(to, size, "%s", value == 1 ? "Low" : "High");
    else if (setting == SET_SCREEN_PLAYING) snprintf(to, size, "%s", value == 1 ? "Dim" : "Off");
    else if (!settings[setting].unit) snprintf(to, size, "On");
    else snprintf(to, size, "%d%s", value, settings[setting].unit);
}

// Lists

typedef struct {
    char title[200], detail[40], tail[12];
} row_t;

// A shelf is a series, or a book that is not in one. The books of a series are together.
static bool same_series(int a, int b) {
    const char *series = host->book(a).series;
    return series[0] && strcmp(series, host->book(b).series) == 0;
}

static int shelf_count(void) {
    int shelves = 0;
    for (int i = 0; i < host->book_count(); i++) shelves += i == 0 || !same_series(i - 1, i);
    return shelves;
}

static int shelf_first(int which) { // its first book
    for (int i = 0; i < host->book_count(); i++)
        if ((i == 0 || !same_series(i - 1, i)) && which-- == 0) return i;
    return 0;
}

static int shelf_size(int which) {
    int first = shelf_first(which), end = first + 1;
    while (end < host->book_count() && same_series(first, end)) end++;
    return host->book_count() ? end - first : 0;
}

static int shelf_of(int which) {
    int shelves = 0;
    for (int i = 1; i <= which; i++) shelves += !same_series(i - 1, i);
    return shelves;
}

static int next_book(int after) { // in the same series, or -1
    return after + 1 < host->book_count() && same_series(after, after + 1) ? after + 1 : -1;
}

static int rows_on(screen_t s) {
    switch (s) {
    case HOME: return 6;
    case SHELVES: return shelf_count();
    case BOOKS: return shelf_size(shelf);
    case BOOK: return 3;
    case CHAPTERS: return host->chapter_count(book);
    case RESTART: return 2;
    case SHOWS: return host->show_count();
    case EPISODES: return host->episode_count(show);
    case EARBUDS: return host->paired_count() + (host->paired_count() ? 3 : 2);
    case DEVICE:
    case FORGET: return 2;
    case PAIRING: return host->found_count();
    case OPTIONS: return SETTINGS + 1; // Player info is last
    default: return 0;
    }
}

static bool tall(screen_t s) { return s == EPISODES || s == PAIRING || s == BOOKS; }
static int rows_shown(screen_t s) { return tall(s) ? 3 : s == HOME ? 6 : 5; }

static void length_text(uint32_t seconds, char *to, size_t size) {
    uint32_t minutes = seconds < 60 ? 1 : (seconds + 30) / 60;
    if (minutes < 60) snprintf(to, size, "%" PRIu32 "m", minutes);
    else snprintf(to, size, "%" PRIu32 "h%02" PRIu32 "m", minutes / 60, minutes % 60);
}

static void book_length(const ui_book_t *b, char *to, size_t size) { // "26h46m left", "Finished"
    char length[12];
    length_text(b->finished || b->position_s > b->length_s ? b->length_s : b->length_s - b->position_s, length, sizeof length);
    snprintf(to, size, "%s%s", b->finished ? "Finished" : length, !b->finished && b->position_s ? " left" : "");
}

static row_t get_row(screen_t s, int i) {
    row_t row = {0};
#define TITLE(...) snprintf(row.title, sizeof row.title, __VA_ARGS__)
#define TAIL(...) snprintf(row.tail, sizeof row.tail, __VA_ARGS__)
    switch (s) {
    case HOME: {
        static const char *const names[] = {"Continue", "Podcasts", "Books", "Earbuds", "Settings", "Connect to Mac"};
        TITLE("%s", names[i]);
        if (i == 1 && host->card_note()) TAIL("%s", strlen(host->card_note()) <= 8 ? host->card_note() : "None");
        else if (i == 1) TAIL("%d", host->show_count());
        else if (i == 2) host->books_note() ? TAIL("None") : TAIL("%d", host->book_count());
        break;
    }
    case SHOWS:
        TITLE("%s", host->show_title(i));
        TAIL("%d", host->episode_count(i));
        break;
    case EPISODES: {
        ui_episode_t e = host->episode(show, i);
        char length[12];
        TITLE("%s", e.title);
        length_text(e.finished || e.position_s > e.length_s ? e.length_s : e.length_s - e.position_s, length, sizeof length);
        // The stronger spacing is drawn as a separate column, see draw_rows
        snprintf(row.detail, sizeof row.detail, "%s\t%s%s", e.date, e.finished ? "Finished" : length,
                 !e.finished && e.position_s ? " left" : "");
        if (!e.finished && !e.position_s) TAIL("New");
        break;
    }
    case SHELVES: {
        int first = shelf_first(i);
        ui_book_t b = host->book(first);
        if (b.series[0]) {
            TITLE("%s", b.series);
            TAIL("%d", shelf_size(i));
        } else {
            TITLE("%s", b.title);
            if (b.finished) TAIL("Done");
            else if (b.position_s) TAIL("%d%%", (int)((uint64_t)b.position_s * 100 / (b.length_s ? b.length_s : 1)));
            else TAIL("New");
        }
        break;
    }
    case BOOKS: {
        ui_book_t b = host->book(shelf_first(shelf) + i);
        TITLE("%s%s%s", b.number, b.number[0] ? ". " : "", b.title);
        book_length(&b, row.detail, sizeof row.detail);
        if (!b.finished && !b.position_s) TAIL("New");
        break;
    }
    case BOOK: {
        ui_book_t b = host->book(book);
        static const char *const names[] = {"", "Chapters", "Start over"};
        TITLE("%s", i ? names[i] : b.position_s && !b.finished ? "Resume" : "Play");
        break;
    }
    case CHAPTERS: {
        ui_chapter_t c = host->chapter(book, i);
        TITLE("%s", c.title);
        length_text(c.length_ms / 1000, row.tail, sizeof row.tail);
        break;
    }
    case RESTART:
        TITLE("%s", i ? "Yes, start over" : "No, keep my place");
        break;
    case EARBUDS: {
        int paired = host->paired_count();
        if (i < paired) {
            TITLE("%s", host->paired_name(i));
            if (host->paired_connected(i)) TAIL("On");
        } else {
            static const char *const names[] = {"Pair new earbuds", "Test sound", "Forget earbuds"};
            TITLE("%s", names[i - paired]);
        }
        break;
    }
    case DEVICE:
        TITLE("%s", i == 1 ? "Forget" : host->paired_connected(device) ? "Disconnect" : "Connect");
        break;
    case FORGET:
        TITLE("%s", i ? "Yes, forget" : "No, keep");
        break;
    case PAIRING: {
        int signal = host->found_signal(i);
        TITLE("%s", host->found_name(i));
        snprintf(row.detail, sizeof row.detail, "%s signal", signal > -60 ? "Strong" : signal > -75 ? "Good" : "Weak");
        break;
    }
    case OPTIONS:
        TITLE("%s", i == SETTINGS ? "Player info" : settings[i].label);
        if (i < SETTINGS) setting_text((ui_setting_t)i, row.tail, sizeof row.tail);
        break;
    default:
        break;
    }
#undef TITLE
#undef TAIL
    return row;
}

// Drawing

static void triangle(int x, int y, int kind, uint16_t color) { // 0 up, 1 down, 2 right
    for (int i = 0; i < 14; i += 2) {
        if (kind == 0) gfx_rect(x + 5 - i / 2, y + i, x + 6 + i / 2, y + i + 1, color);
        if (kind == 1) gfx_rect(x + 5 - i / 2, y + 12 - i, x + 6 + i / 2, y + 13 - i, color);
        if (kind == 2) gfx_rect(x + i, y + i / 2, x + i + 1, y + 13 - i / 2, color);
    }
}

// A line at the top or bottom: what the left and right buttons do, with text between.
static void edge(int y, const char *left, const char *right, const char *middle, uint16_t color) {
    int l = gfx_text(10, y, left, HOT, LEFT, 200), r = 16;
    if (right[0] == '^' || right[0] == 'v') triangle(SCREEN_W - 26, y + 3, right[0] == 'v', HOT);
    else r = gfx_text(SCREEN_W - 10, y, right, HOT, RIGHT, 100);
    gfx_text(160, y, middle, color, CENTER, 2 * (160 - (l > r ? l : r) - 22));
}

static void edges(const char *a, const char *x, const char *b, const char *y, const char *title, const char *status) {
    edge(8, a, x, title, LIT);
    edge(SCREEN_H - 29, b, y, now < message_until ? message : status, now < message_until ? HOT : DIM);
}

static void draw_rows(screen_t s) {
    int count = rows_on(s), shown = rows_shown(s), height = tall(s) ? 56 : s == HOME ? 28 : 34, y = tall(s) || s == HOME ? 38 : 42;
    int left = s == BOOK ? COVER_SIZE + 12 : 0; // the cover is there
    bool bar = count > shown;
    int end = SCREEN_W - (bar ? 22 : 12);
    for (int i = first[s]; i < count && i < first[s] + shown; i++, y += height) {
        row_t row = get_row(s, i);
        bool on = i == selected[s];
        uint16_t color = on ? DARK : LIT;
        if (on) gfx_rect(left + 6, y - 3, end + 4, y + height - (s == HOME ? 5 : 9), LIT);
        int room = end - left - 14;
        if (row.tail[0]) room -= gfx_text(end - 2, y, row.tail, on ? DARK : HOT, RIGHT, 100) + 10;
        uint8_t glyphs[TEXT_MAX * 2];
        int length = gfx_prepare(row.title, glyphs), fits = room / TEXT_W;
        uint32_t still = now - selected_at;
        if (on && length > fits && still > SCROLL_WAIT) { // move a long title along, letter by letter
            if (length > TEXT_MAX - 3) length = TEXT_MAX - 3;
            memset(glyphs + length, 0, 3);
            length += 3;
            int at = (int)((still - SCROLL_WAIT) / SCROLL_MS) % length;
            memcpy(glyphs + length, glyphs, (size_t)(fits < length ? fits : length));
            gfx_glyphs(left + 14, y, glyphs + at, fits, color);
        } else {
            gfx_text(left + 14, y, row.title, color, LEFT, room);
        }
        char *tab = strchr(row.detail, '\t');
        if (tab) *tab = 0;
        int w = row.detail[0] ? gfx_text(14, y + 23, row.detail, on ? DARK : DIM, LEFT, end - 14) : -2 * TEXT_W;
        if (tab) gfx_text(14 + w + 2 * TEXT_W, y + 23, tab + 1, on ? DARK : DIM, LEFT, end - 14 - w - 2 * TEXT_W);
    }
    if (bar) {
        gfx_rect(SCREEN_W - 10, 42, SCREEN_W - 7, 200, UNLIT);
        int top = 42 + 158 * first[s] / count, size = 158 * shown / count;
        gfx_rect(SCREEN_W - 12, top, SCREEN_W - 5, top + (size > 16 ? size : 16), LIT);
    }
}

static void draw_bar(int y, uint32_t part, uint32_t whole) {
    int lit = whole ? (int)(((uint64_t)part * 30 + whole - 1) / whole) : 0;
    for (int i = 0; i < 30; i++) {
        int x = 10 + i * 1005 / 100;
        for (int row = 0; row < 14; row++) {
            int lean = 3 - (row * 3 + 6) / 13;
            gfx_rect(x + lean, y + row, x + lean + 6, y + row, i < lit ? LIT : UNLIT);
        }
    }
}

static void clock_text(uint32_t seconds, bool hours, char *to, size_t size) {
    if (hours || seconds >= 3600)
        snprintf(to, size, "%" PRIu32 ":%02" PRIu32 ":%02" PRIu32, seconds / 3600, seconds / 60 % 60, seconds % 60);
    else snprintf(to, size, "%02" PRIu32 ":%02" PRIu32, seconds / 60, seconds % 60);
}

// The episode title on one or two lines, broken between words
static void draw_title(const char *title) {
    uint8_t glyphs[TEXT_MAX];
    int count = gfx_prepare(title, glyphs), line = 25;
    if (count <= line) {
        gfx_glyphs(160 - count * TEXT_W / 2, 49, glyphs, count, LIT);
        return;
    }
    int cut = line;
    while (cut > 0 && glyphs[cut]) cut--;
    int next = cut + 1;
    if (cut == 0) cut = next = line;
    int rest = count - next;
    if (rest > line) {
        rest = line - 1;
        while (rest > 0 && glyphs[next + rest - 1] == 0) rest--;
        glyphs[next + rest++] = GLYPH_ELLIPSIS;
    }
    gfx_glyphs(160 - cut * TEXT_W / 2, 38, glyphs, cut, LIT);
    gfx_glyphs(160 - rest * TEXT_W / 2, 60, glyphs + next, rest, LIT);
}

static void draw_bars(void) {
    for (int b = 0; b < BARS; b++)
        for (int row = 1; row <= BAR_ROWS; row++) {
            int x = 11 + b * 19, y = 137 - row * 5;
            bool lit = row <= bars.level[b] || row == bars.peak[b], hot = row > BAR_ROWS - 2;
            gfx_rect(x, y, x + 13, y + 3, lit ? hot ? HOT : LIT : hot ? HOT_UNLIT : UNLIT);
        }
}

static void draw_cover(int which, int x, int y) {
    const uint16_t *cover = host->cover(which);
    if (!cover) return; // it appears once it has been read
    for (int row = 0; row < COVER_SIZE; row++)
        memcpy(&gfx_screen[(y + row) * SCREEN_W + x], cover + row * COVER_SIZE, COVER_SIZE * sizeof *cover);
}

// Text on several lines, broken between words, from the left. Returns how many it took.
static int draw_lines(int x, int y, const char *text, int fits, int lines, uint16_t color) {
    uint8_t glyphs[TEXT_MAX + 1];
    int count = gfx_prepare(text, glyphs), at = 0, line = 0;
    for (; line < lines && at < count; line++, y += 22) {
        int length = count - at;
        if (length > fits) {
            bool last = line == lines - 1;
            length = last ? fits - 1 : fits;
            if (!last && glyphs[at + length]) { // not between words yet
                int cut = length;
                while (cut > 0 && glyphs[at + cut - 1]) cut--;
                if (cut) length = cut;
            }
            if (last) {
                while (length > 1 && glyphs[at + length - 1] == 0) length--;
                glyphs[at + length++] = GLYPH_ELLIPSIS;
            }
        }
        gfx_glyphs(x, y, glyphs + at, length, color);
        at += length;
        while (at < count && glyphs[at] == 0) at++;
    }
    return line;
}

static void book_name(const ui_book_t *b, char *to, size_t size) { // where there is little room
    if (b->number[0]) snprintf(to, size, "Book %s", b->number);
    else snprintf(to, size, "%s", b->author);
}

static void draw_volume(int volume) {
    char text[16];
    gfx_text(14, 120, "Volume", LIT, LEFT, 100);
    snprintf(text, sizeof text, "%d", volume);
    gfx_digits(304, 130, text, &digit_font_104, LIT, UNLIT, RIGHT);
    draw_bar(186, (uint32_t)volume, 100);
}

static void draw_book_playing(const ui_playing_t *p, const char *forward, const char *back) {
    ui_book_t b = host->book(p->book);
    char name[60], status[20], time[16];
    book_name(&b, name, sizeof name);
    snprintf(status, sizeof status, "Book %d%%", p->length_ms ? (int)((uint64_t)p->position_ms * 100 / p->length_ms) : 0);
    int next = next_book(p->book);
    if (p->book_over) edges(next >= 0 ? "Next" : "Again", "", "Back", "", name, "Finished");
    else edges(p->playing ? "Pause" : "Play", forward, "Back", back, name, status);
    if (now < volume_until) {
        draw_title(b.title);
        draw_volume(p->volume);
        return;
    }
    draw_cover(p->book, 8, 40);
    const int x = 8 + COVER_SIZE + 10, fits = (SCREEN_W - 6 - x) / TEXT_W;
    if (p->book_over) {
        int lines = draw_lines(x, 38, next >= 0 ? "Next book" : "End of book", fits, 1, HOT);
        if (next >= 0) draw_lines(x, 38 + 28 * lines, host->book(next).title, fits, 5, LIT);
        return;
    }
    draw_lines(x, 38, b.title, fits, 3, LIT);
    if (host->chapter_count(p->book)) draw_lines(x, 110, host->chapter(p->book, host->chapter_now(p->book)).title, fits, 1, DIM);
    clock_text(p->position_ms / 1000, true, time, sizeof time);
    gfx_digits(x, 156, time, &digit_font_34, p->playing ? LIT : HOT, UNLIT, LEFT);
    draw_bar(186, p->position_ms, p->length_ms);
}

static void info_line(int line, const char *label, const char *value) {
    int y = 38 + line * 24, used = label ? gfx_text(14, y, label, DIM, LEFT, 200) : 0;
    gfx_text(306, y, value, LIT, RIGHT, 306 - 14 - used - TEXT_W);
}

static void draw_info(void) {
    ui_info_t i = host->info();
    char text[40], more[16];
    edges("", "", "Back", "", "Player info", "");
    if (i.card_note) snprintf(text, sizeof text, "%s", i.card_note);
    else if (i.counted < 100) snprintf(text, sizeof text, "Counting %d%%", i.counted);
    else snprintf(text, sizeof text, "%d.%d / %d.%d GB", (int)(i.free_mb / 1000), (int)(i.free_mb / 100 % 10),
                  (int)(i.card_mb / 1000), (int)(i.card_mb / 100 % 10));
    info_line(0, i.card_note || i.counted < 100 ? "Card" : "Card free", text);
    snprintf(text, sizeof text, "%d episode%s", i.episodes, i.episodes == 1 ? "" : "s");
    snprintf(more, sizeof more, "%d book%s", i.books, i.books == 1 ? "" : "s");
    info_line(1, text, more);
    snprintf(text, sizeof text, "%d KB free", (int)(i.memory / 1024));
    info_line(2, "Memory", text);
    snprintf(text, sizeof text, "%d gap%s", (int)i.gaps, i.gaps == 1 ? "" : "s");
    info_line(3, "Sound", text);
    const char *name = host->paired_count() ? "Not connected" : "None paired";
    for (int e = 0; e < host->paired_count(); e++)
        if (host->paired_connected(e)) name = host->paired_name(e);
    info_line(4, "Earbuds", name);
    length_text(i.on_s, text, sizeof text);
    info_line(5, "On for", text);
    snprintf(text, sizeof text, "%.6s %.5s", i.built, i.built + 12);
    info_line(6, "Built", text);
}

static void draw_book(void) {
    ui_book_t b = host->book(book);
    char name[60], status[40];
    book_name(&b, name, sizeof name);
    book_length(&b, status, sizeof status);
    edges("Open", "^", "Back", "v", name, status);
    draw_cover(book, 8, 40);
    gfx_text(8, 182, b.title, LIT, LEFT, SCREEN_W - 16);
    draw_rows(BOOK);
}

static void draw_playing(void) {
    ui_playing_t p = host->playing();
    char forward[8], back[8], text[16], left[20] = "-";
    snprintf(forward, sizeof forward, "+%d", values[SET_SKIP_FORWARD]);
    snprintf(back, sizeof back, "-%d", values[SET_SKIP_BACK]);
    if (p.book >= 0) {
        draw_book_playing(&p, forward, back);
        return;
    }
    uint32_t position = p.position_ms / 1000, length = p.length_ms / 1000;
    clock_text(length > position ? length - position : 0, true, left + 1, sizeof left - 1);
    edges(p.playing ? "Pause" : "Play", forward, "Back", back, host->show_title(p.show), left);
    draw_title(host->episode(p.show, p.episode).title);
    if (now < volume_until) {
        draw_volume(p.volume);
        return;
    }
    clock_text(position, false, text, sizeof text);
    if (values[SET_BARS]) {
        draw_bars();
        gfx_digits(160, 161, text, &digit_font_52, LIT, UNLIT, CENTER);
        draw_bar(186, p.position_ms, p.length_ms);
        int x = 160 - gfx_digits_width(&digit_font_52, text) / 2 - 24;
        if (p.playing) {
            triangle(x, 154, 2, LIT);
        } else {
            gfx_rect(x, 153, x + 5, 168, HOT);
            gfx_rect(x + 9, 153, x + 14, 168, HOT);
        }
        return;
    }
    bool hours = position >= 3600;
    gfx_digits(160, 130, text, hours ? &digit_font_84 : &digit_font_104, LIT, UNLIT, CENTER);
    draw_bar(186, p.position_ms, p.length_ms);
    if (!p.playing) {
        gfx_rect(hours ? 2 : 10, 122, hours ? 5 : 15, 137, HOT);
        gfx_rect(hours ? 8 : 19, 122, hours ? 11 : 24, 137, HOT);
    } else if (!hours) {
        triangle(10, 123, 2, LIT);
    }
}

static void draw_mac(void) {
    ui_mac_t mac = host->mac();
    char text[27];
    edges("", "", "Stop", "", "Mac", "Eject when done");
    if (!mac.written_kb) {
        gfx_text(160, 92, mac.seen ? "The Mac has the card" : "Waiting for the Mac", LIT, CENTER, 310);
        if (mac.seen) gfx_text(160, 116, "Press s in podsync", DIM, CENTER, 310);
        return;
    }
    gfx_text(160, 56, "Copied from the Mac", LIT, CENTER, 310);
    snprintf(text, sizeof text, "%" PRIu32, mac.written_kb / 1024);
    gfx_digits(160, 124, text, &digit_font_104, LIT, UNLIT, CENTER);
    gfx_text(160, 186, "MB", LIT, CENTER, 100);
}

static void draw(void) {
    char place[24] = "";
    int count = rows_on(screen);
    ui_earbuds_state_t earbuds = host->earbuds_state();
    static const char *const states[] = {"Not connected", "Searching", "Connecting", "Pairing", "Connected"};
    if (count) snprintf(place, sizeof place, "%d/%d", selected[screen] + 1, count);
    gfx_clear(DARK);
    switch (screen) {
    case HOME:
        edges("Open", "^", "", "v", "PicoPodcast", earbuds == EARBUDS_CONNECTED ? "Earbuds OK"
              : earbuds == EARBUDS_OFF ? "No earbuds" : states[earbuds]);
        break;
    case SHOWS:
        edges(count ? "Open" : "", "^", "Back", "v", "Podcasts", place);
        break;
    case EPISODES:
        edges(count ? "Play" : "", "^", "Back", "v", host->show_title(show), place);
        break;
    case PLAYING:
        draw_playing();
        return;
    case MAC:
        draw_mac();
        return;
    case INFO:
        draw_info();
        return;
    case BOOK:
        draw_book();
        return;
    case SHELVES:
        edges(count ? "Open" : "", "^", "Back", "v", "Books", place);
        break;
    case BOOKS:
        edges("Open", "^", "Back", "v", host->book(shelf_first(shelf)).series, place);
        break;
    case CHAPTERS:
        edges(count ? "Play" : "", "^", "Back", "v", "Chapters", place);
        break;
    case RESTART:
        edges("Open", "^", "Back", "v", "Start over?", "");
        break;
    case EARBUDS:
        edges("Open", "^", "Back", "v", "Earbuds", states[earbuds]);
        break;
    case DEVICE:
        edges("Open", "^", "Back", "v", host->paired_name(device), host->paired_connected(device) ? "Connected" : "");
        break;
    case FORGET:
        edges("Open", "^", "Back", "v", "Forget?", device < 0 ? "All earbuds" : host->paired_name(device));
        break;
    case PAIRING: {
        bool searching = earbuds == EARBUDS_SEARCHING;
        char found[16];
        snprintf(found, sizeof found, "Found %d", count);
        edges(earbuds == EARBUDS_PAIRING ? "" : count ? "Pair" : searching ? "" : "Again", "^", "Back", "v",
              earbuds == EARBUDS_PAIRING ? "Pairing" : searching ? "Searching" : "Pair", found);
        if (!count && searching) {
            gfx_text(160, 92, "Put the earbuds in", LIT, CENTER, 310);
            gfx_text(160, 116, "pairing mode now", LIT, CENTER, 310);
        }
        break;
    }
    case OPTIONS:
        edges(selected[OPTIONS] == SETTINGS ? "Open" : "Change", "^", "Back", "v", "Settings", place);
        break;
    default:
        break;
    }
    draw_rows(screen);
    const char *note = screen == SHELVES ? host->books_note() : screen == CHAPTERS ? "Reading" : host->card_note();
    if (count == 0 && screen != PAIRING) gfx_text(160, 104, note ? note : "Nothing here yet", DIM, CENTER, 310);
}

// Moving around

static void select_row(screen_t s, int row) {
    int count = rows_on(s), shown = rows_shown(s);
    if (row >= count) row = count - 1;
    if (row < 0) row = 0;
    selected[s] = row;
    if (row < first[s]) first[s] = row;
    if (row >= first[s] + shown) first[s] = row - shown + 1;
    if (first[s] > 0 && first[s] + shown > count) first[s] = count > shown ? count - shown : 0;
    selected_at = now;
}

static void go(screen_t to, int row) {
    screen = to;
    volume_until = 0;
    select_row(to, row);
}

static void say(const char *text) {
    if (!text) return;
    snprintf(message, sizeof message, "%s", text);
    message_until = now + MESSAGE_MS;
}

static void show_playing(void) {
    playing_from = screen;
    go(PLAYING, 0);
}

static void open_book(int which) {
    book = which;
    go(BOOK, 0);
}

static void play_book(int which, int chapter) {
    screen_t from = screen == PLAYING ? playing_from : BOOK;
    show_playing();
    playing_from = from;
    say(host->play_book(which, chapter));
}

static void press_a(void) {
    int row = selected[screen], paired = host->paired_count();
    switch (screen) {
    case HOME:
        if (row == 5) {
            say(host->mac_start()); // the screen follows by itself
        } else if (row == 0) {
            if (host->playing().loaded) show_playing();
            else say("Nothing playing");
        } else {
            static const screen_t to[] = {HOME, SHOWS, SHELVES, EARBUDS, OPTIONS};
            go(to[row], row <= 2 ? selected[to[row]] : 0);
        }
        break;
    case SHOWS:
        if (!rows_on(SHOWS)) break;
        if (show != row) first[EPISODES] = selected[EPISODES] = 0;
        show = row;
        go(EPISODES, selected[EPISODES]);
        break;
    case EPISODES:
        if (!rows_on(EPISODES)) break;
        show_playing();
        say(host->play(show, row));
        break;
    case PLAYING: {
        ui_playing_t p = host->playing();
        if (p.book >= 0 && p.book_over && next_book(p.book) >= 0) {
            book = next_book(p.book);
            play_book(book, -1);
        } else {
            say(host->toggle());
        }
        break;
    }
    case SHELVES:
        if (!rows_on(SHELVES)) break;
        if (shelf != row) first[BOOKS] = selected[BOOKS] = 0;
        shelf = row;
        if (host->book(shelf_first(row)).series[0]) go(BOOKS, selected[BOOKS]);
        else open_book(shelf_first(row));
        break;
    case BOOKS:
        open_book(shelf_first(shelf) + row);
        break;
    case BOOK:
        if (row == 0) play_book(book, -1);
        else if (row == 1) go(CHAPTERS, host->chapter_now(book)), find_chapter = !rows_on(CHAPTERS);
        else go(RESTART, 0);
        break;
    case CHAPTERS:
        if (rows_on(CHAPTERS)) play_book(book, row);
        break;
    case RESTART:
        if (row == 1) play_book(book, 0);
        else go(BOOK, 0);
        break;
    case EARBUDS:
        if (row < paired) {
            device = row;
            go(DEVICE, 0);
        } else if (row == paired) {
            was_pairing = false;
            host->search();
            go(PAIRING, 0);
        } else if (row == paired + 1) {
            say(host->test_sound());
        } else {
            device = -1;
            go(FORGET, 0);
        }
        break;
    case DEVICE:
        if (row == 1) {
            go(FORGET, 0);
        } else {
            if (host->paired_connected(device)) host->disconnect();
            else host->connect(device);
            go(EARBUDS, 0);
        }
        break;
    case FORGET:
        if (row == 1) host->forget(device);
        go(EARBUDS, 0);
        break;
    case PAIRING:
        if (host->earbuds_state() == EARBUDS_PAIRING) break;
        if (rows_on(PAIRING)) {
            host->pair(row);
            was_pairing = true;
        } else if (host->earbuds_state() != EARBUDS_SEARCHING) {
            host->search();
        }
        break;
    case OPTIONS:
        if (row == SETTINGS) go(INFO, 0);
        else change_setting((ui_setting_t)row);
        break;
    default:
        break;
    }
}

static void press_b(void) {
    switch (screen) {
    case SHOWS: go(HOME, 1); break;
    case EPISODES: go(SHOWS, show); break;
    case PLAYING:
        if (playing_from == BOOK && host->playing().book >= 0) { // it may have moved on to the next one
            open_book(host->playing().book);
            shelf = shelf_of(book);
        } else {
            go(playing_from == EPISODES ? EPISODES : HOME, playing_from == EPISODES ? selected[EPISODES] : 0);
        }
        break;
    case SHELVES: go(HOME, 2); break;
    case BOOKS: go(SHELVES, shelf); break;
    case BOOK:
        if (host->book(book).series[0]) go(BOOKS, book - shelf_first(shelf));
        else go(SHELVES, shelf);
        break;
    case CHAPTERS: go(BOOK, 1); break;
    case RESTART: go(BOOK, 2); break;
    case EARBUDS: go(HOME, 3); break;
    case DEVICE: go(EARBUDS, device); break;
    case FORGET: go(EARBUDS, 0); break;
    case PAIRING:
        host->stop_search();
        go(EARBUDS, 0);
        break;
    case OPTIONS: go(HOME, 4); break;
    case INFO: go(OPTIONS, SETTINGS); break;
    case MAC: // taking the card away from the Mac without warning could lose files
        if (!host->mac().seen || now < stop_until) {
            host->mac_stop();
        } else {
            stop_until = now + MESSAGE_MS;
            say("Eject on Mac, or B again");
        }
        break;
    default: break;
    }
}

static void move(int step) {
    int count = rows_on(screen);
    if (count) select_row(screen, (selected[screen] + step + count) % count);
}

static void change_volume(int step) {
    int volume = host->playing().volume + step;
    if (volume > values[SET_MAX_VOLUME]) volume = values[SET_MAX_VOLUME];
    host->set_volume(volume < 0 ? 0 : volume);
    volume_until = now + VOLUME_SHOWN_MS;
    if (screen != PLAYING) { // only that screen has room for the big number
        char text[16];
        snprintf(text, sizeof text, "Volume %d", host->playing().volume);
        say(text);
    }
}

void ui_key(ui_key_t key, bool down, uint32_t at) {
    now = at;
    if (keys[key].down == down) return;
    keys[key].down = down;
    last_press = last_key = now;
    dirty = true;
    if (key >= KEY_LOUDER) { // these work on every screen, and leave a dark screen dark
        if (down) {
            keys[key].repeat = now + REPEAT_WAIT;
            change_volume(key == KEY_LOUDER ? 5 : -5);
        }
        return;
    }
    if (down) {
        keys[key].held = false;
        keys[key].since = now;
        keys[key].repeat = now + (screen == PLAYING ? HOLD_MS : REPEAT_WAIT);
        if (!awake || splash || resting) { // the first press only brings the screen back
            awake = true;
            splash = resting = false;
            keys[key].held = skip_release = true;
            keys[key].repeat = UINT32_MAX;
            return;
        }
        skip_release = false;
        message_until = 0;
        if (key == KEY_A) press_a();
        if (key == KEY_B) press_b();
        if (key >= KEY_X && screen != PLAYING) {
            move(key == KEY_X ? -1 : 1);
            skip_release = true;
        }
    } else if (key >= KEY_X && screen == PLAYING && !keys[key].held && !skip_release) {
        host->skip(key == KEY_X ? values[SET_SKIP_FORWARD] * 1000 : -values[SET_SKIP_BACK] * 1000);
    }
}

static void repeat_keys(void) {
    for (int key = KEY_X; key < KEYS; key++) {
        if (!keys[key].down || keys[key].repeat == UINT32_MAX || (int32_t)(now - keys[key].repeat) < 0) continue;
        keys[key].held = true;
        keys[key].repeat = now + REPEAT_MS;
        last_press = now;
        dirty = true;
        if (key <= KEY_Y && screen == PLAYING && host->playing().book >= 0) {
            host->step_chapter(key == KEY_X ? 1 : -1);
            keys[key].repeat = UINT32_MAX; // once for each press
        } else if (key >= KEY_LOUDER || screen == PLAYING) change_volume(key == KEY_X || key == KEY_LOUDER ? 5 : -5);
        else move(key == KEY_X ? -1 : 1);
    }
}

// A number that changes whenever something on the screen does
static uint32_t fingerprint(void) {
    ui_playing_t p = host->playing();
    uint32_t h = 17;
#define ADD(x) h = h * 31 + (uint32_t)(x)
    ADD(host->earbuds_state());
    ADD(host->paired_count());
    ADD(host->found_count());
    ADD(host->show_count());
    for (const char *c = host->card_note(); c && *c; c++) ADD(*c);
    ADD(now < message_until);
    if (screen == INFO) {
        ui_info_t i = host->info();
        ADD(i.card_note != NULL);
        ADD(i.counted);
        ADD(i.episodes);
        ADD(i.memory / 1024);
        ADD(i.gaps);
        ADD(i.on_s / 60);
    }
    if (screen == MAC) {
        ADD(host->mac().seen);
        ADD((host->mac().written_kb + 1023) / 1024);
    }
    if (screen == PLAYING) {
        ADD(p.playing);
        ADD(p.position_ms / 1000);
        ADD(p.volume);
        ADD(p.show);
        ADD(p.episode);
        ADD(now < volume_until);
        ADD(p.book);
        ADD(p.book_over);
        if (p.book >= 0) {
            ADD(host->cover(p.book) != NULL);
            ADD(host->chapter_count(p.book));
        }
        for (int b = 0; b < BARS && values[SET_BARS] && p.book < 0; b++) ADD(bars.level[b] * 16 + bars.peak[b]);
    } else if (now - selected_at > SCROLL_WAIT && rows_on(screen)) {
        uint8_t glyphs[TEXT_MAX];
        row_t row = get_row(screen, selected[screen]);
        if (gfx_prepare(row.title, glyphs) > 18) ADD((now - selected_at - SCROLL_WAIT) / SCROLL_MS);
    }
    if (screen == BOOK) ADD(host->cover(book) != NULL);
    if (screen == CHAPTERS) ADD(rows_on(CHAPTERS));
    ADD(host->book_count());
    if (screen == PAIRING)
        for (int i = 0; i < host->found_count(); i++)
            for (const char *c = host->found_name(i); *c; c++) ADD(*c);
#undef ADD
    return h;
}

static void follow_changes(void) {
    ui_earbuds_state_t earbuds = host->earbuds_state();
    bool mac = host->mac().on;
    if (mac && screen != MAC) {
        if (screen == PAIRING) host->stop_search();
        go(MAC, 0);
        stop_until = 0;
        awake = dirty = true;
        splash = resting = false;
    }
    if (screen == CHAPTERS && find_chapter && rows_on(CHAPTERS)) { // open the list at the current one
        find_chapter = false;
        select_row(CHAPTERS, host->chapter_now(book));
    }
    if (screen == MAC) last_press = now; // stays on, to show how it is going
    if (!mac && screen == MAC) go(HOME, 0);
    if (screen == PAIRING && was_pairing) {
        if (earbuds == EARBUDS_CONNECTED) {
            was_pairing = false;
            go(EARBUDS, 0);
            say("Paired");
        } else if (earbuds == EARBUDS_OFF) {
            was_pairing = false;
            say("Pairing failed");
        }
    }
    if ((screen == DEVICE || screen == FORGET) && device >= host->paired_count()) go(EARBUDS, 0);
    int count = rows_on(screen);
    if (screen != PLAYING && selected[screen] >= count && selected[screen] > 0) select_row(screen, count - 1);
}

void ui_start(const ui_host_t *with, uint32_t at) {
    host = with;
    now = last_press = selected_at = at;
    memset(selected, 0, sizeof selected);
    memset(first, 0, sizeof first);
    memset(keys, 0, sizeof keys);
    volume_until = message_until = 0;
    screen = HOME;
    show = shelf = book = 0;
    awake = dirty = true;
    splash = resting = false;
}

void ui_splash(void) {
    splash = true;
    logo_at = now;
}

void ui_library_changed(void) {
    show = shelf = book = 0;
    selected[SHELVES] = first[SHELVES] = selected[BOOKS] = first[BOOKS] = 0;
    selected[SHOWS] = first[SHOWS] = selected[EPISODES] = first[EPISODES] = 0;
    if (screen == SHOWS || screen == EPISODES || screen == PLAYING || screen >= SHELVES) go(HOME, 0);
    dirty = true;
}

void ui_say(const char *text) {
    say(text);
    dirty = true;
}

void ui_pair(void) {
    awake = true;
    resting = false;
    last_press = now;
    was_pairing = false;
    host->search();
    go(PAIRING, 0);
    dirty = true;
}

bool ui_awake(void) { return awake; }

int ui_brightness(void) {
    int full = values[SET_BRIGHTNESS];
    return !awake ? 0 : !dimmed ? full : full > DIM_PERCENT ? DIM_PERCENT : DIM_PERCENT / 2;
}

// While something plays, the screen can dim or go dark to make a battery last
static void save_power(void) {
    static bool was_playing;
    bool plays = host->playing().playing;
    if (plays && !was_playing) last_key = now;
    was_playing = plays;
    bool idle = plays && awake && !splash && now - last_key >= SAVE_POWER_MS;
    dimmed = idle && values[SET_SCREEN_PLAYING] == 1;
    if (idle && values[SET_SCREEN_PLAYING] == 2) awake = false;
}

// Whether the logo is showing. Sets drawn if the picture changed.
static bool show_logo(bool *drawn) {
    static uint32_t drawn_at;
    uint32_t shown = now - logo_at;
    if (splash && (shown >= SPLASH_MOST_MS || (shown >= SPLASH_MS && !host->starting()))) {
        splash = false;
        dirty = true;
        last_press = now; // the time until the screen rests starts here
    }
    if (resting && now - last_press >= DARK_MS) awake = resting = false;
    if (!splash && !resting) return false;
    if (dirty || now - drawn_at >= LOGO_FRAME_MS - 5) { // looks come 20 ms apart, more or less
        logo_draw(shown, splash, !dirty);
        drawn_at = now;
        dirty = false;
        *drawn = true;
    }
    return true;
}

bool ui_update(uint32_t at) {
    static uint32_t drawn;
    now = at;
    repeat_keys();
    follow_changes();
    if (awake && host->playing().playing) { // playing counts as use, but leaves a dark screen dark
        last_press = now;
        if (resting) dirty = true;
        resting = false;
    }
    save_power();
    int off = values[SET_SCREEN_OFF];
    if (awake && !splash && !resting && off && now - last_press > (uint32_t)off * 1000) {
        resting = dirty = true;
        logo_at = now;
    }
    bool logo_drawn = false;
    if (show_logo(&logo_drawn)) return logo_drawn;
    if (!awake) return false;
    static uint32_t bars_at;
    if (screen == PLAYING && values[SET_BARS] && host->playing().book < 0 && now - bars_at >= BARS_MS) {
        bars_at = now;
        host->bars(&bars);
    }
    uint32_t print = fingerprint();
    if (!dirty && print == drawn) return false;
    drawn = print;
    dirty = false;
    draw();
    return true;
}

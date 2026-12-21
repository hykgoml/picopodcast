#include "ui.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "gfx.h"

#define LIT RGB(0x58fbf2)
#define DIM RGB(0x2c9a98)
#define HOT RGB(0xff8a3c)
#define UNLIT RGB(0x0b2428)
#define DARK RGB(0x040a0b)

#define HOLD_MS 500      // before X or Y becomes volume
#define REPEAT_WAIT 400  // before a held button repeats in lists
#define REPEAT_MS 120
#define VOLUME_SHOWN_MS 1500
#define MESSAGE_MS 2500
#define SCROLL_WAIT 1200 // before a long title moves
#define SCROLL_MS 250

typedef enum { HOME, SHOWS, EPISODES, PLAYING, EARBUDS, DEVICE, FORGET, PAIRING, OPTIONS, SCREENS } screen_t;

static const ui_host_t *host;
static screen_t screen;
static int selected[SCREENS], first[SCREENS];
static int show, device; // device -1 means all
static screen_t playing_from;
static uint32_t now, last_press, selected_at, volume_until, message_until;
static char message[27];
static bool awake, dirty, skip_release, was_pairing;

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
    [SET_SCREEN_OFF] = {"Screen off", "s", "Never", {10, 15, 30, 60, 120, 0}, 6},
    [SET_AUTOPLAY] = {"Autoplay", NULL, "Off", {0, 1}, 2},
    [SET_SLEEP] = {"Sleep timer", "m", "Off", {0, 15, 30, 45, 60, 90}, 6},
    [SET_LIGHT] = {"Status light", NULL, "Off", {0, 1, 2}, 3},
};
static int values[SETTINGS] = {15, 30, 80, 75, 120, 1, 0, 1};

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
    else if (setting == SET_LIGHT) snprintf(to, size, "%s", value == 1 ? "Low" : "High");
    else if (!settings[setting].unit) snprintf(to, size, "On");
    else snprintf(to, size, "%d%s", value, settings[setting].unit);
}

// Lists

typedef struct {
    char title[200], detail[40], tail[12];
} row_t;

static int rows_on(screen_t s) {
    switch (s) {
    case HOME: return 4;
    case SHOWS: return host->show_count();
    case EPISODES: return host->episode_count(show);
    case EARBUDS: return host->paired_count() + (host->paired_count() ? 3 : 2);
    case DEVICE:
    case FORGET: return 2;
    case PAIRING: return host->found_count();
    case OPTIONS: return SETTINGS;
    default: return 0;
    }
}

static bool tall(screen_t s) { return s == EPISODES || s == PAIRING; }
static int rows_shown(screen_t s) { return tall(s) ? 3 : 5; }

static void length_text(uint32_t seconds, char *to, size_t size) {
    uint32_t minutes = seconds < 60 ? 1 : (seconds + 30) / 60;
    if (minutes < 60) snprintf(to, size, "%" PRIu32 "m", minutes);
    else snprintf(to, size, "%" PRIu32 "h%02" PRIu32 "m", minutes / 60, minutes % 60);
}

static row_t get_row(screen_t s, int i) {
    row_t row = {0};
#define TITLE(...) snprintf(row.title, sizeof row.title, __VA_ARGS__)
#define TAIL(...) snprintf(row.tail, sizeof row.tail, __VA_ARGS__)
    switch (s) {
    case HOME: {
        static const char *const names[] = {"Continue", "Podcasts", "Earbuds", "Settings"};
        TITLE("%s", names[i]);
        if (i == 1 && host->card_note()) TAIL("%s", strlen(host->card_note()) <= 8 ? host->card_note() : "None");
        else if (i == 1) TAIL("%d", host->show_count());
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
        TITLE("%s", settings[i].label);
        setting_text((ui_setting_t)i, row.tail, sizeof row.tail);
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
    int count = rows_on(s), shown = rows_shown(s), height = tall(s) ? 56 : 34, y = tall(s) ? 38 : 42;
    bool bar = count > shown;
    int end = SCREEN_W - (bar ? 22 : 12);
    for (int i = first[s]; i < count && i < first[s] + shown; i++, y += height) {
        row_t row = get_row(s, i);
        bool on = i == selected[s];
        uint16_t color = on ? DARK : LIT;
        if (on) gfx_rect(6, y - 3, end + 4, y + height - 9, LIT);
        int room = end - 14;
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
            gfx_glyphs(14, y, glyphs + at, fits, color);
        } else {
            gfx_text(14, y, row.title, color, LEFT, room);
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

static void draw_playing(void) {
    ui_playing_t p = host->playing();
    char forward[8], back[8], text[16], left[20] = "-";
    snprintf(forward, sizeof forward, "+%d", values[SET_SKIP_FORWARD]);
    snprintf(back, sizeof back, "-%d", values[SET_SKIP_BACK]);
    uint32_t position = p.position_ms / 1000, length = p.length_ms / 1000;
    clock_text(length > position ? length - position : 0, true, left + 1, sizeof left - 1);
    edges(p.playing ? "Pause" : "Play", forward, "Back", back, host->show_title(p.show), left);
    draw_title(host->episode(p.show, p.episode).title);
    if (now < volume_until) {
        gfx_text(14, 120, "Volume", LIT, LEFT, 100);
        snprintf(text, sizeof text, "%d", p.volume);
        gfx_digits(304, 130, text, &digit_font_104, LIT, UNLIT, RIGHT);
        draw_bar(186, (uint32_t)p.volume, 100);
        return;
    }
    clock_text(position, false, text, sizeof text);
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
        edges("Change", "^", "Back", "v", "Settings", place);
        break;
    default:
        break;
    }
    draw_rows(screen);
    const char *note = host->card_note();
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

static void press_a(void) {
    int row = selected[screen], paired = host->paired_count();
    switch (screen) {
    case HOME:
        if (row == 0) {
            if (host->playing().loaded) show_playing();
            else say("Nothing playing");
        } else {
            go(row == 1 ? SHOWS : row == 2 ? EARBUDS : OPTIONS, row == 1 ? selected[SHOWS] : 0);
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
    case PLAYING:
        say(host->toggle());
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
        change_setting((ui_setting_t)row);
        break;
    default:
        break;
    }
}

static void press_b(void) {
    switch (screen) {
    case SHOWS: go(HOME, 1); break;
    case EPISODES: go(SHOWS, show); break;
    case PLAYING: go(playing_from == EPISODES ? EPISODES : HOME, playing_from == EPISODES ? selected[EPISODES] : 0); break;
    case EARBUDS: go(HOME, 2); break;
    case DEVICE: go(EARBUDS, device); break;
    case FORGET: go(EARBUDS, 0); break;
    case PAIRING:
        host->stop_search();
        go(EARBUDS, 0);
        break;
    case OPTIONS: go(HOME, 3); break;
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
    last_press = now;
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
        if (!awake) { // the first press only lights the screen
            awake = true;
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
        if (key >= KEY_LOUDER || screen == PLAYING) change_volume(key == KEY_X || key == KEY_LOUDER ? 5 : -5);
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
    if (screen == PLAYING) {
        ADD(p.playing);
        ADD(p.position_ms / 1000);
        ADD(p.volume);
        ADD(p.show);
        ADD(p.episode);
        ADD(now < volume_until);
    } else if (now - selected_at > SCROLL_WAIT && rows_on(screen)) {
        uint8_t glyphs[TEXT_MAX];
        row_t row = get_row(screen, selected[screen]);
        if (gfx_prepare(row.title, glyphs) > 18) ADD((now - selected_at - SCROLL_WAIT) / SCROLL_MS);
    }
    if (screen == PAIRING)
        for (int i = 0; i < host->found_count(); i++)
            for (const char *c = host->found_name(i); *c; c++) ADD(*c);
#undef ADD
    return h;
}

static void follow_changes(void) {
    ui_earbuds_state_t earbuds = host->earbuds_state();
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
    show = 0;
    awake = dirty = true;
}

void ui_library_changed(void) {
    show = 0;
    selected[SHOWS] = first[SHOWS] = selected[EPISODES] = first[EPISODES] = 0;
    if (screen == SHOWS || screen == EPISODES || screen == PLAYING) go(HOME, 0);
    dirty = true;
}

void ui_say(const char *text) {
    say(text);
    dirty = true;
}

void ui_pair(void) {
    awake = true;
    last_press = now;
    was_pairing = false;
    host->search();
    go(PAIRING, 0);
    dirty = true;
}

bool ui_awake(void) { return awake; }

bool ui_update(uint32_t at) {
    static uint32_t drawn;
    now = at;
    repeat_keys();
    follow_changes();
    int off = values[SET_SCREEN_OFF];
    if (awake && off && now - last_press > (uint32_t)off * 1000) awake = false;
    if (!awake) return false;
    uint32_t print = fingerprint();
    if (!dirty && print == drawn) return false;
    drawn = print;
    dirty = false;
    draw();
    return true;
}

#include "card.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "ff.h"
#include "json.h"
#include "sd.h"

#define FOLDER "/podcasts/"
#define PROGRESS FOLDER "progress.json"
#define PLAYER FOLDER "player.json"
#define TITLE_MAX 120

card_library_t card;

static FATFS volume;
static FIL audio;
static bool audio_open;

static const char *const setting_names[CARD_SETTINGS] = {
    "skip_back_s", "skip_forward_s", "max_volume", "brightness", "screen_timeout_s", "autoplay", "sleep_timer_min",
    "status_light"};
static const char *const request_names[REQUESTS] = {"pair_headphones", "forget_headphones", "clear_progress"};

// Reading JSON files

typedef struct {
    FIL file;
    uint8_t buffer[512];
    UINT have, used;
    bool failed;
} reader_t;

static reader_t reader;
static json_t json;

static int next_byte(void *context) {
    reader_t *r = context;
    if (r->used == r->have) {
        r->used = 0;
        if (f_read(&r->file, r->buffer, sizeof r->buffer, &r->have) != FR_OK) {
            r->failed = true;
            r->have = 0;
        }
        if (r->have == 0) return -1;
    }
    return r->buffer[r->used++];
}

static void copy_key(char *to, size_t size) { // json.text is reused by the value
    size_t length = strlen(json.text);
    if (length >= size) length = size - 1;
    memcpy(to, json.text, length);
    to[length] = 0;
}

typedef enum { READ_OK, READ_ABSENT, READ_DAMAGED, READ_VERSION, READ_FAILED } read_t;

// Reads an object, calling each for every key but "version". The key is in json.text and
// each must read the value. All must be well formed and the version right.
static read_t read_json(const char *path, bool (*each)(const char *key)) {
    memset(&reader, 0, sizeof reader);
    FRESULT opened = f_open(&reader.file, path, FA_READ);
    if (opened == FR_NO_FILE || opened == FR_NO_PATH) return READ_ABSENT;
    if (opened != FR_OK) return READ_FAILED;
    json_start(&json, next_byte, &reader);
    read_t result = READ_DAMAGED;
    int64_t version = 0;
    json_kind_t kind = JSON_ERROR;
    if (json_next(&json) == JSON_OBJECT) {
        while (json_key(&json, &kind)) {
            char key[32];
            copy_key(key, sizeof key);
            if (strcmp(key, "version") == 0) {
                if (json_next(&json) != JSON_NUMBER) break;
                version = json.number;
                if (version != 1) break;
            } else if (!each(key)) {
                break;
            }
        }
        if (kind == JSON_OBJECT_END && version == 1) result = READ_OK;
        else if (version > 1) result = READ_VERSION;
    }
    if (reader.failed) result = READ_FAILED;
    f_close(&reader.file);
    return result;
}

static bool skip_value(void) { return json_skip(&json, json_next(&json)); }

static bool parse_id(const char *text, uint64_t *id) {
    *id = 0;
    int i = 0;
    for (; text[i]; i++) {
        char c = text[i];
        int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (digit < 0 || i == 16) return false;
        *id = *id << 4 | (uint64_t)digit;
    }
    return i == 16 && *id != 0;
}

// library.json

static bool keep_text(const char *text, uint32_t *offset) {
    size_t length = strlen(text);
    if (length > TITLE_MAX) {
        length = TITLE_MAX;
        while (length > 0 && ((uint8_t)text[length] & 0xC0) == 0x80) length--;
    }
    if (card.text_used + length + 1 > CARD_TEXT) return false;
    *offset = card.text_used;
    memcpy(card.text + card.text_used, text, length);
    card.text[card.text_used + length] = 0;
    card.text_used += (uint32_t)length + 1;
    return true;
}

static bool read_episode(void) {
    card_episode_t e = {0};
    json_kind_t kind;
    bool titled = false, fits = card.episode_count < CARD_EPISODES && !card.cut_short;
    while (json_key(&json, &kind)) {
        char key[16];
        copy_key(key, sizeof key);
        kind = json_next(&json);
        if (kind == JSON_STRING && strcmp(key, "id") == 0) {
            parse_id(json.text, &e.id);
        } else if (kind == JSON_STRING && strcmp(key, "title") == 0) {
            if (fits && !titled) titled = fits = keep_text(json.text, &e.title);
        } else if (kind == JSON_STRING && strcmp(key, "path") == 0) {
            e.path_at = json.start;
        } else if (kind == JSON_STRING && strcmp(key, "published") == 0) {
            int year, month, day;
            if (sscanf(json.text, "%4d-%2d-%2d", &year, &month, &day) == 3 && year > 0 && month >= 1 &&
                month <= 12 && day >= 1 && day <= 31) {
                e.year = (uint16_t)year;
                e.month = (uint8_t)month;
                e.day = (uint8_t)day;
            }
        } else if (kind == JSON_NUMBER && strcmp(key, "duration_s") == 0) {
            if (json.number > 0 && json.number < 1000000) e.length_s = (uint32_t)json.number;
        } else if (!json_skip(&json, kind)) {
            return false;
        }
    }
    if (kind != JSON_OBJECT_END) return false;
    if (!fits) card.cut_short = true;
    else if (e.id && e.path_at && titled) card.episodes[card.episode_count++] = e;
    return true;
}

static bool read_show(void) {
    card_show_t show = {.first = (uint16_t)card.episode_count};
    bool titled = false;
    json_kind_t kind;
    while (json_key(&json, &kind)) {
        char key[16];
        copy_key(key, sizeof key);
        kind = json_next(&json);
        if (kind == JSON_STRING && strcmp(key, "title") == 0) {
            if (!titled && !keep_text(json.text, &show.title)) card.cut_short = true;
            else titled = true;
        } else if (kind == JSON_ARRAY && strcmp(key, "episodes") == 0) {
            while ((kind = json_next(&json)) == JSON_OBJECT)
                if (!read_episode()) return false;
            if (kind != JSON_ARRAY_END) return false;
        } else if (!json_skip(&json, kind)) {
            return false;
        }
    }
    if (kind != JSON_OBJECT_END) return false;
    show.count = (uint16_t)(card.episode_count - show.first);
    if (show.count == 0) return true;
    if (!titled || card.show_count == CARD_SHOWS) {
        card.episode_count = show.first;
        card.cut_short = card.cut_short || card.show_count == CARD_SHOWS;
    } else {
        card.shows[card.show_count++] = show;
    }
    return true;
}

static bool read_library(const char *key) {
    if (strcmp(key, "shows") != 0) return skip_value();
    if (json_next(&json) != JSON_ARRAY) return false;
    json_kind_t kind;
    while ((kind = json_next(&json)) == JSON_OBJECT)
        if (!read_show()) return false;
    return kind == JSON_ARRAY_END;
}

// progress.json

static bool read_position(void) {
    uint64_t id;
    card_episode_t *episode = NULL;
    if (parse_id(json.text, &id))
        for (int i = 0; i < card.episode_count && !episode; i++)
            if (card.episodes[i].id == id) episode = &card.episodes[i];
    json_kind_t kind = json_next(&json);
    if (kind != JSON_OBJECT) return json_skip(&json, kind);
    while (json_key(&json, &kind)) {
        bool position = strcmp(json.text, "position_s") == 0, finished = strcmp(json.text, "finished") == 0;
        kind = json_next(&json);
        if (position && kind == JSON_NUMBER && episode && json.number >= 0 && json.number < 1000000)
            episode->position_s = (uint32_t)json.number;
        else if (finished && (kind == JSON_TRUE || kind == JSON_FALSE) && episode) episode->finished = kind == JSON_TRUE;
        else if (!json_skip(&json, kind)) return false;
    }
    return kind == JSON_OBJECT_END;
}

static bool read_progress(const char *key) {
    json_kind_t kind = json_next(&json);
    if (kind == JSON_NUMBER && strcmp(key, "cleared") == 0) {
        card.cleared = (uint32_t)json.number;
    } else if (kind == JSON_STRING && strcmp(key, "current") == 0) {
        parse_id(json.text, &card.current);
    } else if (kind == JSON_OBJECT && strcmp(key, "episodes") == 0) {
        while (json_key(&json, &kind))
            if (!read_position()) return false;
        return kind == JSON_OBJECT_END;
    } else {
        return json_skip(&json, kind);
    }
    return true;
}

static void forget_progress(void) {
    card.current = 0;
    for (int i = 0; i < card.episode_count; i++) {
        card.episodes[i].position_s = 0;
        card.episodes[i].finished = false;
    }
}

// settings.json and player.json

static bool read_settings_into(int *to) {
    json_kind_t kind = json_next(&json);
    if (kind != JSON_OBJECT) return json_skip(&json, kind);
    while (json_key(&json, &kind)) {
        int which = 0;
        while (which < CARD_SETTINGS && strcmp(json.text, setting_names[which]) != 0) which++;
        kind = json_next(&json);
        int value = kind == JSON_NUMBER && json.number >= 0 && json.number <= 1000 ? (int)json.number
                    : kind == JSON_TRUE ? 1 : kind == JSON_FALSE ? 0 : -1;
        if (which < CARD_SETTINGS && value >= 0) to[which] = value;
        else if (!json_skip(&json, kind)) return false;
    }
    return kind == JSON_OBJECT_END;
}

static bool read_settings(const char *key) {
    if (strcmp(key, "settings") == 0) return read_settings_into(card.from_mac);
    json_kind_t kind = json_next(&json);
    if (strcmp(key, "requests") != 0 || kind != JSON_OBJECT) return json_skip(&json, kind);
    while (json_key(&json, &kind)) {
        int which = 0;
        while (which < REQUESTS && strcmp(json.text, request_names[which]) != 0) which++;
        kind = json_next(&json);
        if (which < REQUESTS && kind == JSON_NUMBER) card.requests[which] = (uint32_t)json.number;
        else if (!json_skip(&json, kind)) return false;
    }
    return kind == JSON_OBJECT_END;
}

static bool read_player(const char *key) {
    if (strcmp(key, "settings") == 0) return read_settings_into(card.own);
    if (strcmp(key, "settings_seen") == 0) return read_settings_into(card.seen);
    json_kind_t kind = json_next(&json);
    if (kind == JSON_NUMBER && strcmp(key, "volume") == 0 && json.number >= 0 && json.number <= 100) {
        card.volume = (int)json.number;
        return true;
    }
    return json_skip(&json, kind);
}

static void nothing_known(int *values) {
    for (int i = 0; i < CARD_SETTINGS; i++) values[i] = -1;
}

card_state_t card_load(void) {
    audio_open = false;
    memset(&card, 0, sizeof card);
    card.volume = -1;
    nothing_known(card.from_mac);
    nothing_known(card.seen);
    nothing_known(card.own);
    f_mount(NULL, "", 0);
    if (!sd_start()) return CARD_NONE;
    FRESULT mounted = f_mount(&volume, "", 1);
    if (mounted != FR_OK) return mounted == FR_NO_FILESYSTEM ? CARD_UNREADABLE : CARD_NONE;

    // Settings matter even if there are no podcasts yet
    if (read_json(FOLDER "settings.json", read_settings) == READ_FAILED) return CARD_NONE;
    read_t player = read_json(PLAYER, read_player);
    if (player == READ_ABSENT || player == READ_DAMAGED) player = read_json(FOLDER "player.new", read_player);
    if (player == READ_FAILED) return CARD_NONE;

    read_t library = read_json(FOLDER "library.json", read_library);
    if (library != READ_OK) {
        card.show_count = card.episode_count = 0;
        return library == READ_FAILED ? CARD_NONE : library == READ_ABSENT ? CARD_EMPTY
               : library == READ_VERSION ? CARD_VERSION : CARD_DAMAGED;
    }

    read_t progress = read_json(PROGRESS, read_progress);
    if (progress == READ_ABSENT || progress == READ_DAMAGED) {
        // The power may have gone between removing the old file and renaming the new one
        forget_progress();
        progress = read_json(FOLDER "progress.new", read_progress);
        if (progress != READ_OK) {
            forget_progress();
            card.cleared = 0;
        }
    }
    if (progress == READ_FAILED) return CARD_NONE;
    card.keep_progress = progress == READ_VERSION;
    if (card.cleared != card.requests[REQUEST_CLEAR] && !card.keep_progress) {
        forget_progress();
        card.cleared = card.requests[REQUEST_CLEAR];
        if (!card_save_progress()) return CARD_NONE;
    }
    return card.episode_count ? CARD_READY : CARD_EMPTY;
}

bool card_here(void) { return sd_check(); }

// Writing. A new file is finished before the old one goes, so losing power at any
// moment leaves one of them whole.

typedef struct {
    FIL file;
    bool good;
} writer_t;

static writer_t writer;

static void put(const char *format, ...) {
    char line[128];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof line, format, arguments);
    va_end(arguments);
    UINT written;
    if (!writer.good) return;
    writer.good = length > 0 && length < (int)sizeof line &&
                  f_write(&writer.file, line, (UINT)length, &written) == FR_OK && written == (UINT)length;
}

static bool start_file(const char *path) {
    writer.good = f_open(&writer.file, path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
    return writer.good;
}

static bool finish_file(const char *from, const char *to) {
    writer.good = f_close(&writer.file) == FR_OK && writer.good;
    if (!writer.good) return false;
    FRESULT removed = f_unlink(to);
    if (removed != FR_OK && removed != FR_NO_FILE) return false;
    return f_rename(from, to) == FR_OK;
}

bool card_save_progress(void) {
    if (card.keep_progress) return true;
    if (!start_file(FOLDER "progress.new")) return false;
    put("{\"version\": 1, \"cleared\": %" PRIu32 ",", card.cleared);
    if (card.current) put("\n\"current\": \"%016" PRIx64 "\",", card.current);
    put("\n\"episodes\": {");
    const char *comma = "";
    for (int i = 0; i < card.episode_count; i++) {
        const card_episode_t *e = &card.episodes[i];
        if (!e->position_s && !e->finished) continue;
        put("%s\n\"%016" PRIx64 "\": {\"position_s\": %" PRIu32 ", \"finished\": %s}", comma, e->id, e->position_s,
            e->finished ? "true" : "false");
        comma = ",";
    }
    put("\n}}\n");
    return finish_file(FOLDER "progress.new", PROGRESS);
}

bool card_save_player(const char *text) {
    if (!start_file(FOLDER "player.new")) return false;
    UINT length = (UINT)strlen(text), written;
    writer.good = f_write(&writer.file, text, length, &written) == FR_OK && written == length;
    return finish_file(FOLDER "player.new", PLAYER);
}

typedef struct {
    char *to;
    size_t size, used;
    bool good;
} text_t;

static void add(text_t *t, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(t->to + t->used, t->size - t->used, format, arguments);
    va_end(arguments);
    if (length < 0 || (size_t)length >= t->size - t->used) t->good = false;
    else t->used += (size_t)length;
}

static void add_settings(text_t *t, const char *name, const int values[CARD_SETTINGS]) {
    add(t, ",\n\"%s\": {", name);
    const char *comma = "";
    for (int i = 0; i < CARD_SETTINGS; i++) {
        if (values[i] < 0) continue;
        if (strcmp(setting_names[i], "autoplay") == 0) add(t, "%s\"autoplay\": %s", comma, values[i] ? "true" : "false");
        else add(t, "%s\"%s\": %d", comma, setting_names[i], values[i]);
        comma = ", ";
    }
    add(t, "}");
}

// The length of the UTF-8 character at c, or 0 if it is broken (names can be cut short)
static int whole_character(const uint8_t *c) {
    int length = c[0] < 0x80 ? 1 : c[0] >= 0xC2 && c[0] < 0xE0 ? 2 : (c[0] & 0xF0) == 0xE0 ? 3
                 : c[0] >= 0xF0 && c[0] < 0xF5 ? 4 : 0;
    for (int i = 1; i < length; i++)
        if ((c[i] & 0xC0) != 0x80) return 0;
    return length;
}

bool card_player_json(char *to, size_t size, const card_headphones_t *headphones, int count,
                      const uint32_t handled[REQUESTS], const int settings[CARD_SETTINGS], int level) {
    text_t t = {to, size, 0, true};
    add(&t, "{\"version\": 1,\n\"headphones\": [");
    for (int i = 0; i < count; i++) {
        add(&t, "%s{\"name\": \"", i ? ", " : "");
        for (const uint8_t *c = (const uint8_t *)headphones[i].name; *c;) {
            int length = whole_character(c);
            if (length == 0) add(&t, "?");
            else if (*c == '"' || *c == '\\') add(&t, "\\%c", *c);
            else if (*c < 0x20 || *c == 0x7F) add(&t, " ");
            else add(&t, "%.*s", length, (const char *)c);
            c += length ? length : 1;
        }
        add(&t, "\", \"working\": %s}", headphones[i].working ? "true" : "false");
    }
    add(&t, "],\n\"handled\": {");
    for (int i = 0; i < REQUESTS; i++) add(&t, "%s\"%s\": %" PRIu32, i ? ", " : "", request_names[i], handled[i]);
    add(&t, "}");
    add_settings(&t, "settings", settings);
    add_settings(&t, "settings_seen", card.from_mac);
    add(&t, ",\n\"volume\": %d}\n", level);
    return t.good;
}

// Episodes

uint32_t card_open(int index) {
    static char path[sizeof FOLDER + sizeof json.text];
    if (audio_open) f_close(&audio);
    audio_open = false;
    if (index < 0 || index >= card.episode_count) return 0;
    memset(&reader, 0, sizeof reader);
    if (f_open(&reader.file, FOLDER "library.json", FA_READ) != FR_OK) return 0;
    bool found = f_lseek(&reader.file, card.episodes[index].path_at) == FR_OK;
    json_start(&json, next_byte, &reader);
    found = found && json_next(&json) == JSON_STRING && !reader.failed;
    f_close(&reader.file);
    // Paths stay inside the podcasts folder
    if (!found || !json.text[0] || json.text[0] == '/' || strstr(json.text, "..") == json.text ||
        strstr(json.text, "/../")) return 0;
    snprintf(path, sizeof path, "%s%s", FOLDER, json.text);
    if (f_open(&audio, path, FA_READ) != FR_OK) return 0;
    audio_open = true;
    return (uint32_t)f_size(&audio);
}

size_t card_read(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    UINT got = 0;
    if (!audio_open) return 0;
    if (f_tell(&audio) != offset && f_lseek(&audio, offset) != FR_OK) return 0;
    if (f_read(&audio, to, (UINT)len, &got) != FR_OK) return 0;
    return got;
}

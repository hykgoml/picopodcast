#include "card.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "ff.h"
#include "json.h"
#include "sd.h"

#define FOLDER "/Podcasts/"
#define BOOKS "/Books/"
#define PROGRESS FOLDER "progress.json"
#define PLAYER FOLDER "player.json"
#define TITLE_MAX 120

card_library_t card;
card_space_t card_space;

static FATFS volume;
static FIL audio;
static bool audio_open;
static const char *book_folder; // cards from before 2026-12-25 have books among the podcasts, until the next sync
static DWORD audio_map[512]; // where the pieces of an open book are, so that jumping about is quick

static const char *const setting_names[CARD_SETTINGS] = {
    "skip_back_s", "skip_forward_s", "max_volume", "brightness", "screen_timeout_s", "autoplay", "sleep_timer_min",
    "status_light", "sound_bars", "screen_while_playing"};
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

// books.json

static bool read_book(void) {
    card_book_t b = {0};
    json_kind_t kind;
    bool titled = false, fits = card.book_count < CARD_BOOKS;
    const card_book_t *before = card.book_count ? &card.books[card.book_count - 1] : NULL;
    while (json_key(&json, &kind)) {
        char key[16];
        copy_key(key, sizeof key);
        kind = json_next(&json);
        if (kind == JSON_STRING && strcmp(key, "id") == 0) {
            parse_id(json.text, &b.id);
        } else if (kind == JSON_STRING && strcmp(key, "title") == 0) {
            if (fits && !titled) titled = fits = keep_text(json.text, &b.title);
        } else if (kind == JSON_STRING && strcmp(key, "author") == 0) {
            if (fits && !b.author) fits = keep_text(json.text, &b.author);
        } else if (kind == JSON_STRING && strcmp(key, "series") == 0) {
            if (!fits || b.series || !json.text[0]) continue;
            uint32_t start = card.text_used;
            fits = keep_text(json.text, &b.series);
            if (fits && before && before->series && strcmp(card.text + before->series, card.text + b.series) == 0) {
                b.series = before->series;
                card.text_used = start;
            }
        } else if (kind == JSON_STRING && strcmp(key, "number") == 0) {
            copy_key(b.number, sizeof b.number);
        } else if (kind == JSON_STRING && strcmp(key, "path") == 0) {
            b.path_at = json.start;
        } else if (kind == JSON_NUMBER && json.number >= 0 && json.number < INT32_MAX) {
            uint32_t value = (uint32_t)json.number;
            if (strcmp(key, "duration_s") == 0) b.length_s = value;
            if (strcmp(key, "position_s") == 0) b.mac_position_s = value;
            if (strcmp(key, "mark") == 0) b.mark = value;
        } else if (kind == JSON_TRUE && strcmp(key, "finished") == 0) {
            b.mac_finished = true;
        } else if (!json_skip(&json, kind)) {
            return false;
        }
    }
    if (kind != JSON_OBJECT_END) return false;
    if (fits && titled && b.id && b.path_at) card.books[card.book_count++] = b;
    return true;
}

static bool read_books(const char *key) {
    json_kind_t kind = json_next(&json);
    if (kind == JSON_NUMBER && strcmp(key, "cleared") == 0) {
        card.books_cleared = (uint32_t)json.number;
        return true;
    }
    if (kind != JSON_ARRAY || strcmp(key, "books") != 0) return json_skip(&json, kind);
    while ((kind = json_next(&json)) == JSON_OBJECT)
        if (!read_book()) return false;
    return kind == JSON_ARRAY_END;
}

// progress.json

static bool read_book_place(void) {
    uint64_t id;
    card_book_t place = {0}, *book = NULL;
    bool known = parse_id(json.text, &id), marked = false, placed = false;
    place.id = id;
    json_kind_t kind = json_next(&json);
    if (kind != JSON_OBJECT) return json_skip(&json, kind);
    while (json_key(&json, &kind)) {
        char key[16];
        copy_key(key, sizeof key);
        kind = json_next(&json);
        bool number = kind == JSON_NUMBER && json.number >= 0 && json.number < INT32_MAX;
        if (number && strcmp(key, "mark") == 0) place.mark = (uint32_t)json.number, marked = true;
        else if (number && strcmp(key, "position_s") == 0) place.position_s = (uint32_t)json.number, placed = true;
        else if (kind == JSON_TRUE && strcmp(key, "finished") == 0) place.finished = true;
        else if (!json_skip(&json, kind)) return false;
    }
    if (kind != JSON_OBJECT_END) return false;
    if (!known || !marked || !placed) return true;
    if (card.books_list != LIST_READY) {
        if (card.kept_books < CARD_BOOKS) card.books[card.kept_books++] = place;
        return true;
    }
    for (int i = 0; i < card.book_count && !book; i++)
        if (card.books[i].id == id) book = &card.books[i];
    if (book && book->mark == place.mark) { // otherwise the Mac has changed it since
        book->position_s = place.position_s;
        book->finished = place.finished;
    }
    return true;
}

static bool read_position(void) {
    uint64_t id;
    card_episode_t *episode = NULL;
    if (parse_id(json.text, &id)) {
        for (int i = 0; i < card.episode_count && !episode; i++)
            if (card.episodes[i].id == id) episode = &card.episodes[i];
        if (card.podcasts_list != LIST_READY && card.kept_episodes < CARD_EPISODES) {
            episode = &card.episodes[card.kept_episodes++];
            *episode = (card_episode_t){.id = id};
        }
    }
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
    } else if (kind == JSON_OBJECT && strcmp(key, "books") == 0) {
        while (json_key(&json, &kind))
            if (!read_book_place()) return false;
        return kind == JSON_OBJECT_END;
    } else {
        return json_skip(&json, kind);
    }
    return true;
}

// Back to how things are without progress.json: unplayed, except that the Mac may know
// places in books, which count unless they are from before the last request to clear them.
static void places_from_mac(void) {
    card.current = 0;
    card.kept_episodes = card.kept_books = 0;
    bool use = card.books_cleared == card.requests[REQUEST_CLEAR];
    for (int i = 0; i < card.book_count; i++) {
        card_book_t *b = &card.books[i];
        b->position_s = use ? b->mac_position_s : 0;
        b->finished = use && b->mac_finished;
    }
    for (int i = 0; i < card.episode_count; i++) {
        card.episodes[i].position_s = 0;
        card.episodes[i].finished = false;
    }
}

static void clear_progress(void) {
    int kept = card.kept_books; // these keep their marks
    places_from_mac();
    card.kept_books = kept;
    for (int i = 0; i < kept; i++) {
        card.books[i].position_s = 0;
        card.books[i].finished = false;
    }
    card.cleared = card.requests[REQUEST_CLEAR];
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

static card_list_t list_state(read_t read) {
    return read == READ_OK ? LIST_READY : read == READ_ABSENT ? LIST_ABSENT : read == READ_VERSION ? LIST_VERSION : LIST_DAMAGED;
}

card_state_t card_load(void) {
    audio_open = false;
    memset(&card, 0, sizeof card);
    card.volume = -1;
    nothing_known(card.from_mac);
    nothing_known(card.seen);
    nothing_known(card.own);
    memset(&card_space, 0, sizeof card_space);
    f_mount(NULL, "", 0);
    if (!sd_start()) return CARD_NONE;
    FRESULT mounted = f_mount(&volume, "", 1);
    if (mounted != FR_OK) return mounted == FR_NO_FILESYSTEM ? CARD_UNREADABLE : CARD_NONE;

    // Settings matter even if there are no podcasts yet
    if (read_json(FOLDER "settings.json", read_settings) == READ_FAILED) return CARD_NONE;
    read_t player = read_json(PLAYER, read_player);
    if (player == READ_ABSENT || player == READ_DAMAGED) player = read_json(FOLDER "player.new", read_player);
    if (player == READ_FAILED) return CARD_NONE;

    card.text_used = 1; // so that offset 0 means none
    book_folder = BOOKS;
    read_t books = read_json(BOOKS "books.json", read_books);
    if (books == READ_ABSENT) {
        books = read_json(FOLDER "books.json", read_books);
        if (books != READ_ABSENT) book_folder = FOLDER;
    }
    if (books == READ_FAILED) return CARD_NONE;
    card.books_list = list_state(books);
    if (books != READ_OK) card.book_count = 0;
    read_t library = read_json(FOLDER "library.json", read_library);
    if (library == READ_FAILED) return CARD_NONE;
    card.podcasts_list = list_state(library);
    if (library != READ_OK) card.show_count = card.episode_count = 0;
    if (card.episode_count + card.book_count == 0)
        return library == READ_VERSION || books == READ_VERSION ? CARD_VERSION
               : library == READ_DAMAGED || books == READ_DAMAGED ? CARD_DAMAGED : CARD_EMPTY;
    places_from_mac();

    read_t progress = read_json(PROGRESS, read_progress);
    if (progress == READ_ABSENT || progress == READ_DAMAGED) {
        // The power may have gone between removing the old file and renaming the new one
        places_from_mac();
        progress = read_json(FOLDER "progress.new", read_progress);
        if (progress != READ_OK) {
            places_from_mac();
            card.cleared = 0;
        }
    }
    if (progress == READ_FAILED) return CARD_NONE;
    card.keep_progress = progress == READ_VERSION;
    if (card.cleared != card.requests[REQUEST_CLEAR] && !card.keep_progress) {
        clear_progress();
        if (!card_save_progress()) return CARD_NONE;
    }
    return CARD_READY;
}

bool card_here(void) { return sd_check(); }

bool card_count_space(void) {
    static uint32_t entries[512]; // of the file table, 4 sectors at a time
    if (volume.fs_type != FS_FAT32 && volume.fs_type != FS_FAT16) return true;
    const uint32_t size = volume.fs_type == FS_FAT32 ? 4 : 2, fits = sizeof entries / size;
    card_space.total = volume.n_fatent - 2;
    card_space.cluster_bytes = volume.csize * 512u;
    for (int piece = 0; piece < 8 && card_space.counted < card_space.total; piece++) {
        uint32_t entry = card_space.counted + 2, first = entry / fits * fits; // the first two are not clusters
        uint32_t end = volume.n_fatent - first < fits ? volume.n_fatent - first : fits;
        if (!sd_read((uint32_t)volume.fatbase + first * size / 512, (uint8_t *)entries, (end * size + 511) / 512)) return false;
        for (uint32_t i = entry - first; i < end; i++)
            card_space.free += size == 4 ? (entries[i] & 0x0FFFFFFF) == 0 : ((const uint16_t *)entries)[i] == 0;
        card_space.counted = first + end - 2;
    }
    return true;
}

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
    for (int i = 0; i < card.episode_count + card.kept_episodes; i++) {
        const card_episode_t *e = &card.episodes[i];
        if (!e->position_s && !e->finished) continue;
        put("%s\n\"%016" PRIx64 "\": {\"position_s\": %" PRIu32 ", \"finished\": %s}", comma, e->id, e->position_s,
            e->finished ? "true" : "false");
        comma = ",";
    }
    put("\n},\n\"books\": {");
    comma = "";
    for (int i = 0; i < card.book_count + card.kept_books; i++) {
        const card_book_t *b = &card.books[i];
        put("%s\n\"%016" PRIx64 "\": {\"mark\": %" PRIu32 ", \"position_s\": %" PRIu32 ", \"finished\": %s}", comma, b->id,
            b->mark, b->position_s, b->finished ? "true" : "false");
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

// Episodes and books

// Finds a path kept in one of the lists and puts it, with an ending, after its folder
static const char *find_path(const char *list, uint32_t at, const char *folder, const char *ending) {
    static char path[sizeof FOLDER + sizeof json.text + 8];
    memset(&reader, 0, sizeof reader);
    if (f_open(&reader.file, list, FA_READ) != FR_OK) return NULL;
    bool found = f_lseek(&reader.file, at) == FR_OK;
    json_start(&json, next_byte, &reader);
    found = found && json_next(&json) == JSON_STRING && !reader.failed;
    f_close(&reader.file);
    // Paths stay inside the folder
    if (!found || !json.text[0] || json.text[0] == '/' || strstr(json.text, "..") == json.text ||
        strstr(json.text, "/../")) return NULL;
    snprintf(path, sizeof path, "%s%s%s", folder, json.text, ending);
    return path;
}

static uint32_t open_audio(const char *path) {
    if (!path || f_open(&audio, path, FA_READ) != FR_OK) return 0;
    audio_open = true;
    return (uint32_t)f_size(&audio);
}

static void close_audio(void) {
    if (audio_open) f_close(&audio);
    audio_open = false;
}

uint32_t card_open(int index) {
    close_audio();
    if (index < 0 || index >= card.episode_count) return 0;
    return open_audio(find_path(FOLDER "library.json", card.episodes[index].path_at, FOLDER, ""));
}

static const char *book_path(int index, const char *ending) {
    if (index < 0 || index >= card.book_count) return NULL;
    const char *list = book_folder[1] == 'B' ? BOOKS "books.json" : FOLDER "books.json";
    return find_path(list, card.books[index].path_at, book_folder, ending);
}

uint32_t card_open_book(int index) {
    close_audio();
    uint32_t size = open_audio(book_path(index, ".mp3"));
    if (!size) return 0;
    audio_map[0] = sizeof audio_map / sizeof *audio_map;
    audio.cltbl = audio_map;
    if (f_lseek(&audio, CREATE_LINKMAP) != FR_OK) audio.cltbl = NULL; // in too many pieces: slower, but works
    return size;
}

static card_chapters_t *chapters;

static bool read_chapter(void) {
    json_kind_t kind;
    int at = chapters->count;
    bool fits = at < CARD_CHAPTERS, timed = false;
    if (fits) memset(&chapters->list[at], 0, sizeof chapters->list[at]);
    while (json_key(&json, &kind)) {
        bool title = strcmp(json.text, "title") == 0, start = strcmp(json.text, "start_ms") == 0;
        kind = json_next(&json);
        if (title && kind == JSON_STRING) {
            size_t length = strlen(json.text), most = sizeof chapters->list[0].title - 1;
            if (length > most)
                for (length = most; length > 0 && ((uint8_t)json.text[length] & 0xC0) == 0x80;) length--;
            if (fits) memcpy(chapters->list[at].title, json.text, length);
        } else if (start && kind == JSON_NUMBER && json.number >= 0 && json.number < UINT32_MAX) {
            if (fits) chapters->list[at].start_ms = (uint32_t)json.number;
            timed = true;
        } else if (!json_skip(&json, kind)) {
            return false;
        }
    }
    if (kind != JSON_OBJECT_END) return false;
    // The first is at 0 and each comes after the one before
    if (fits && timed && (at ? chapters->list[at].start_ms > chapters->list[at - 1].start_ms : chapters->list[0].start_ms == 0))
        chapters->count++;
    return true;
}

static bool read_chapters(const char *key) {
    if (strcmp(key, "chapters") != 0) return skip_value();
    if (json_next(&json) != JSON_ARRAY) return false;
    json_kind_t kind;
    while ((kind = json_next(&json)) == JSON_OBJECT)
        if (!read_chapter()) return false;
    return kind == JSON_ARRAY_END;
}

bool card_read_chapters(int index, card_chapters_t *to) {
    chapters = to;
    to->count = 0;
    const char *path = book_path(index, ".json");
    if (path && read_json(path, read_chapters) == READ_OK && to->count) return true;
    to->count = 1;
    to->list[0].start_ms = 0;
    snprintf(to->list[0].title, sizeof to->list[0].title, "Whole book");
    return false;
}

bool card_read_cover(int index, uint16_t to[CARD_COVER * CARD_COVER]) {
    static FIL file;
    const UINT size = CARD_COVER * CARD_COVER * 2;
    UINT got = 0;
    const char *path = book_path(index, ".cover");
    if (!path || f_open(&file, path, FA_READ) != FR_OK) return false;
    bool good = f_size(&file) == size && f_read(&file, to, size, &got) == FR_OK && got == size;
    f_close(&file);
    return good;
}

size_t card_read(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    UINT got = 0;
    if (!audio_open) return 0;
    if (f_tell(&audio) != offset && f_lseek(&audio, offset) != FR_OK) return 0;
    if (f_read(&audio, to, (UINT)len, &got) != FR_OK) return 0;
    return got;
}

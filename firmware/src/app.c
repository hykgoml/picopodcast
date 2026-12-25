#include "app.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "card.h"
#include "platform.h"
#include "player.h"
#include "spectrum.h"
#include "usb_card.h"

#define CHIME_SAMPLES (SAMPLE_RATE * 6 / 10)
#define SAVE_PLAYING_MS 30000 // how much of your place losing power can cost
#define SAVE_SOON_MS 2000     // after a change, in case there are more
#define CHECK_MS 3000         // between looks at an idle card
#define HANDLED_TAG 0x504F4452 // "PODR"

extern const uint8_t clip_start[], clip_end[]; // for testing without a card

// What is loaded: an episode's index in card.episodes, a book's in card.books after
// BOOK, or one of these
#define NOTHING -1
#define CLIP -2
#define BOOK 10000
#define STEP_BACK_MS 10000       // on returning to a book
#define LONG_PAUSE_MS (5 * 60000) // counts as returning
#define COUNT_MS 60 // between pieces of the free space, leaving time for sound
#define INTO_CHAPTER_MS 5000     // further in than this, "previous" is the start of this one
static int loaded = NOTHING, loaded_show;
static bool must_open; // loaded is not open yet; it will start at open_ms
static uint32_t open_ms;
static bool playing, repeat, resume_on_connect;
static uint32_t sleep_at; // when the sleep timer ends, or 0
static int volume = 70, chime_at = CHIME_SAMPLES;
static int32_t gain;

// Books
static bool returning;     // step back a little when it next plays
static uint32_t paused_at;
static bool book_over;     // the loaded book has just reached its end
static uint32_t sleep_end; // where the sleep timer's chapter ends, or 0 if not worked out yet
typedef struct {
    int book; // whose they are, or -1
    card_chapters_t c;
} chapters_t;
static chapters_t playing_chapters = {.book = -1}, shown_chapters = {.book = -1};
static uint16_t cover[CARD_COVER * CARD_COVER];
static int cover_book = -1, wanted_cover = -1, wanted_chapters = -1;
static bool cover_good;

static int loaded_book(void) { return loaded >= BOOK ? loaded - BOOK : -1; }
static bool from_card(void) { return loaded >= 0; }

static uint32_t now_ms(void) { return platform_ms(); }
static bool due(uint32_t at) { return (int32_t)(now_ms() - at) >= 0; }

// The card. Only the second core touches it, one job at a time; see card_tick.

static card_state_t card_state = CARD_NONE;
static bool looked; // for a card, at least once
static enum { IDLE, LOADING, CHECKING, OPENING, SAVING_PLACE, SAVING_PLAYER, LENDING, READING_CHAPTERS, READING_COVER,
              COUNTING } job;
static bool count_wanted;
static uint32_t count_at;
static chapters_t *chapters_read; // what the job is filling
static int book_read;
static uint32_t load_at, check_at;
static bool place_changed, player_changed;
static uint32_t save_place_at, save_player_at;
static uint32_t handled[REQUESTS];
static enum { NOT_LENT, LEND_SOON, LENT } lending; // the card, to a computer over USB
static bool lend_read_only;
static uint32_t computer_at; // when there last was one
#define COMPUTER_GONE_MS 3000

static void save_place(uint32_t wait_ms) {
    uint32_t at = now_ms() + wait_ms;
    if (!place_changed || (int32_t)(at - save_place_at) < 0) save_place_at = at;
    place_changed = true;
}

static void save_player(void) {
    player_changed = true;
    save_player_at = now_ms() + SAVE_SOON_MS;
}

static uint32_t position_ms(void) { return loaded == NOTHING ? 0 : must_open ? open_ms : player_position_ms(); }

static uint32_t length_ms(void) {
    uint32_t ms = must_open || loaded == NOTHING ? 0 : player_duration_ms();
    if (ms || !from_card()) return ms;
    return (loaded_book() >= 0 ? card.books[loaded_book()].length_s : card.episodes[loaded].length_s) * 1000;
}

static uint64_t loaded_id(void) { return loaded_book() >= 0 ? card.books[loaded_book()].id : card.episodes[loaded].id; }

// A book's chapters, or NULL if they are not in memory
static const card_chapters_t *chapters_of(int book) {
    return book < 0 ? NULL : playing_chapters.book == book ? &playing_chapters.c : shown_chapters.book == book ? &shown_chapters.c : NULL;
}

static int chapter_at(const card_chapters_t *c, uint32_t ms) {
    int low = 0, high = c->count - 1;
    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (c->list[middle].start_ms <= ms) low = middle;
        else high = middle - 1;
    }
    return low;
}

// Notes the place in memory. It reaches the card later.
static void note_place(uint32_t wait_ms) {
    if (!from_card() || card_state != CARD_READY) return;
    if (loaded_book() >= 0) card.books[loaded_book()].position_s = position_ms() / 1000;
    else card.episodes[loaded].position_s = position_ms() / 1000;
    card.current = loaded_id();
    save_place(wait_ms);
}

// For headphones that do not let the player set their volume, the sound itself is made quieter
static void set_volume(int percent) {
    volume = percent;
    gain = volume * volume * 32768 / 10000; // hearing is not linear
    save_player();
}

static void update_sound(void) { headphones_sound(playing || chime_at < CHIME_SAMPLES); }

static void print_time(uint32_t ms) { printf("%" PRIu32 ":%02" PRIu32, ms / 60000, ms / 1000 % 60); }

void app_set_volume(int percent) {
    int most = ui_setting(SET_MAX_VOLUME);
    set_volume(percent < 0 ? 0 : percent > most ? most : percent);
    headphones_set_volume(volume);
}

static void set_sleep(void) {
    uint32_t minutes = (uint32_t)ui_setting(SET_SLEEP);
    sleep_at = minutes > SLEEP_CHAPTER ? (now_ms() + minutes * 60000) | 1 : 0;
    sleep_end = 0;
}

static void load(int which, int show, uint32_t ms) {
    loaded = which;
    loaded_show = show;
    must_open = true;
    open_ms = ms;
    book_over = returning = false;
}

static void load_episode(int index) {
    const card_episode_t *e = &card.episodes[index];
    int show = 0;
    while (show < card.show_count - 1 && index >= card.shows[show + 1].first) show++;
    load(index, show, e->length_s && e->position_s >= e->length_s ? 0 : e->position_s * 1000);
}

static void load_book(int index, uint32_t ms) {
    load(BOOK + index, -1, ms);
    returning = ms > 0;
}

static void set_playing(bool on) {
    playing = on;
    if (!on) paused_at = now_ms();
    if (on && loaded_book() >= 0) card.books[loaded_book()].finished = book_over = false;
    printf("%s at ", on ? "Playing" : "Paused");
    print_time(position_ms());
    printf("\n");
    note_place(on ? SAVE_SOON_MS : 0);
    update_sound();
}

// On returning to a book, starts a little earlier, but not before the chapter. Without the
// chapters this waits; card_tick reads them first and then calls it.
static void step_back(void) {
    const card_chapters_t *c = chapters_of(loaded_book());
    if (!returning || !c) return;
    returning = false;
    uint32_t at = position_ms(), start = c->list[chapter_at(c, at)].start_ms;
    uint32_t to = at > start + STEP_BACK_MS ? at - STEP_BACK_MS : start;
    if (must_open) open_ms = to;
    else player_seek(to);
}

void app_play(bool on) {
    if (on && lending != NOT_LENT) return;
    if (on && !headphones_connected()) {
        printf("No headphones are connected. Type: connect\n");
        return;
    }
    if (on && loaded == NOTHING) {
        printf("Nothing is loaded. Type: episodes\n");
        return;
    }
    if (!on && !playing) return;
    if (on) {
        if (!must_open && player_ended()) player_seek(0);
        set_sleep();
        if (loaded_book() >= 0 && now_ms() - paused_at >= LONG_PAUSE_MS) returning = true;
        step_back();
    }
    set_playing(on);
}

static void move_to(uint32_t ms) {
    uint32_t length = length_ms();
    if (length && ms > length) ms = length;
    returning = book_over = false;
    sleep_end = 0;
    if (must_open) open_ms = ms;
    else player_seek(ms);
    note_place(SAVE_SOON_MS);
    printf("Moved to ");
    print_time(position_ms());
    printf("\n");
}

void app_skip(int32_t ms) {
    if (loaded == NOTHING) return;
    int32_t to = (int32_t)position_ms() + ms;
    move_to(to < 0 ? 0 : (uint32_t)to);
}

void app_start_over(void) {
    if (loaded != NOTHING) move_to(0);
}

void app_chime(void) {
    chime_at = 0;
    update_sound();
}

// Called by the Bluetooth code for each small block of sound

static void next_audio(int16_t *out, int samples) {
    if (chime_at < CHIME_SAMPLES) { // two rising notes
        for (int i = 0; i < samples; i++, chime_at++) {
            int half = CHIME_SAMPLES / 2, at = chime_at % half;
            float fade = at < 400 ? (float)at / 400 : (float)(half - at) / (float)half;
            float hz = chime_at < half ? 660.0f : 880.0f;
            out[i] = chime_at < CHIME_SAMPLES
                         ? (int16_t)(9000 * fade * sinf(2 * (float)M_PI * hz * (float)at / SAMPLE_RATE)) : 0;
        }
    } else if (playing && !must_open) {
        player_read(out, samples);
    } else {
        memset(out, 0, (size_t)samples * sizeof *out);
    }
    spectrum_add(out, samples); // before the volume, so that quiet listening still shows
    int32_t scale = headphones_volume_works() && volume ? 32768 : gain;
    for (int i = 0; i < samples; i++) out[i] = (int16_t)(out[i] * scale >> 15);
}

static void on_button(button_t button) {
    static const char *const names[] = {"play", "pause", "forward", "back"};
    printf("Headphone button: %s\n", names[button]);
    if (button == BUTTON_PLAY) app_play(true);
    if (button == BUTTON_PAUSE) app_play(false);
    if (button == BUTTON_FORWARD) app_skip(ui_setting(SET_SKIP_FORWARD) * 1000);
    if (button == BUTTON_BACK) app_skip(-ui_setting(SET_SKIP_BACK) * 1000);
}

static void on_connected(bool connected, bool newly_paired) {
    if (!connected) {
        resume_on_connect = playing;
        if (playing) app_play(false);
    } else if (newly_paired) {
        app_chime();
    } else if (resume_on_connect) {
        app_play(true);
    }
    if (connected) {
        resume_on_connect = false;
        save_player(); // the order they were used in
    }
}

static void on_volume(int percent) {
    if (percent > ui_setting(SET_MAX_VOLUME)) app_set_volume(percent); // back down to the most allowed
    else set_volume(percent);
}

static const char *card_note(void) {
    if (lending != NOT_LENT) return "In use by the Mac";
    switch (card_state) {
    case CARD_READY: return NULL;
    case CARD_NONE: return looked ? "No card" : "Reading";
    case CARD_UNREADABLE: return "Card is not FAT32";
    case CARD_EMPTY: return "No podcasts yet";
    case CARD_VERSION: return "Player needs updating";
    default: return "Sync the card again";
    }
}

static const char *podcasts_note(void) {
    if (lending != NOT_LENT || card_state != CARD_READY) return card_note();
    return card.podcasts_list == LIST_DAMAGED ? "Sync the card again" : card.podcasts_list == LIST_VERSION ? "Player needs updating"
           : card.episode_count ? NULL : "No podcasts yet";
}

static const char *books_note(void) {
    if (lending != NOT_LENT || card_state != CARD_READY) return card_state == CARD_EMPTY ? "No books yet" : card_note();
    return card.books_list == LIST_DAMAGED ? "Sync the card again" : card.books_list == LIST_VERSION ? "Player needs updating"
           : card.book_count ? NULL : "No books yet";
}

static bool starting(void) { return !looked; }

bool app_card_trouble(void) {
    return looked && card_state != CARD_READY && card_state != CARD_EMPTY && card_state != CARD_VERSION;
}

void app_print_status(void) {
    headphones_print_status();
    const char *note = card_note();
    if (note) printf("Card: %s\n", note);
    else printf("Card: %d shows, %d episodes%s, %d books\n", card.show_count, card.episode_count,
                card.cut_short ? " (there are more than fit)" : "", card.book_count);
    if (loaded_book() >= 0) printf("Loaded: %s\n", card.text + card.books[loaded_book()].title);
    else if (loaded >= 0) printf("Loaded: %s\n", card.text + card.episodes[loaded].title);
    printf("%s at ", playing ? "Playing" : "Paused");
    print_time(position_ms());
    printf(" of ");
    print_time(length_ms());
    printf(", volume %d%%%s\n", volume, repeat ? ", repeating" : "");
    player_stats_t s = player_stats();
    printf("Decoder: %" PRIu32 " us per 26 ms, longest %" PRIu32 ", gaps %" PRIu32 ", spare stack %" PRIu32
           ", longest card job %" PRIu32 "\n", s.average_us, s.longest_us, s.gaps, s.stack_free, s.longest_job_us);
    printf("Running for ");
    print_time(now_ms());
    printf("\n");
}

void app_print_episodes(void) {
    if (card_state != CARD_READY) printf("%s\n", card_note());
    for (int s = 0, i = 0; card_state == CARD_READY && s < card.show_count; s++) {
        printf("%s\n", card.text + card.shows[s].title);
        for (; i < card.shows[s].first + card.shows[s].count; i++)
            printf("  %d. %s%s\n", i + 1, card.text + card.episodes[i].title, card.episodes[i].finished ? " [finished]" : "");
    }
}

void app_print_books(void) {
    for (int i = 0; i < card.book_count && card_state == CARD_READY; i++) {
        const card_book_t *b = &card.books[i];
        printf("%d. %s %s %s, at %" PRIu32 " of %" PRIu32 " s%s\n", i + 1, card.text + b->series, b->number, card.text + b->title,
               b->position_s, b->length_s, b->finished ? " [finished]" : "");
    }
}

void app_stay_paused(void) { resume_on_connect = false; }

bool app_toggle_repeat(void) { return repeat = !repeat; }

void app_init(void) {
    app_set_volume(volume);
    player_start();
}

// Must run after Bluetooth starts, which is what opens the Pico's own storage
static void first_time(void) {
    static bool done;
    if (done || !headphones_ready()) return;
    done = true;
    if (!platform_load(HANDLED_TAG, handled, sizeof handled)) memset(handled, 0, sizeof handled);
    if (headphones_paired_count() == 0) ui_pair();
}

// Things asked for on the Mac. Each is done once.
static void do_requests(void) {
    if (card_state == CARD_NONE || card_state == CARD_UNREADABLE || !headphones_ready()) return;
    uint32_t before[REQUESTS];
    memcpy(before, handled, sizeof handled);
    if (card.requests[REQUEST_FORGET] != handled[REQUEST_FORGET]) {
        printf("The Mac asked to forget all headphones\n");
        headphones_forget(0);
        ui_pair();
    } else if (card.requests[REQUEST_PAIR] != handled[REQUEST_PAIR]) {
        printf("The Mac asked to pair new headphones\n");
        ui_pair();
    }
    handled[REQUEST_FORGET] = card.requests[REQUEST_FORGET];
    handled[REQUEST_PAIR] = card.requests[REQUEST_PAIR];
    if (card_state == CARD_READY && !card.keep_progress) handled[REQUEST_CLEAR] = card.cleared;
    if (memcmp(before, handled, sizeof handled) == 0) return;
    platform_save(HANDLED_TAG, handled, sizeof handled);
    save_player();
}

static int load_job(void) { return (int)card_load(); }
static int check_job(void) { return card_here(); }
static int place_job(void) { return card_save_progress(); }
static char player_text[2048];
static int player_text_job(void) { return card_save_player(player_text); }

static size_t read_clip(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    memcpy(to, clip_start + offset, len);
    return len;
}

static int chapters_job(void) { return card_read_chapters(book_read, &chapters_read->c); }
static int cover_job(void) { return card_read_cover(book_read, cover); }

static int count_job(void) { return card_count_space(); }

static source_t open_loaded(int which) {
    if (which == CLIP) return (source_t){read_clip, NULL, (uint32_t)(clip_end - clip_start)};
    return (source_t){card_read, NULL, which >= BOOK ? card_open_book(which - BOOK) : card_open(which)};
}

static bool write_player_text(void) {
    card_headphones_t list[8];
    int count = headphones_paired_count(), values[CARD_SETTINGS];
    if (count > 8) count = 8;
    for (int i = 0; i < count; i++)
        list[i] = (card_headphones_t){headphones_paired_name(i), headphones_paired_working(i)};
    for (int i = 0; i < CARD_SETTINGS; i++) values[i] = ui_setting((ui_setting_t)i);
    return card_player_json(player_text, sizeof player_text, list, count, handled, values, volume);
}

// An episode being played when the card went, to carry on with if it comes back
static uint64_t held_id;
static uint32_t held_ms;

static void forget_book_files(void) {
    playing_chapters.book = shown_chapters.book = cover_book = wanted_cover = wanted_chapters = -1;
}

static void card_gone(void) {
    if (card_state == CARD_READY) printf("The card was taken out or stopped working\n");
    if (loaded >= 0) {
        held_id = loaded_id();
        held_ms = position_ms();
        if (playing) {
            playing = false;
            update_sound();
        }
        loaded = NOTHING;
        must_open = false;
    }
    bool had = card_state != CARD_NONE;
    lending = NOT_LENT;
    forget_book_files();
    card_state = CARD_NONE;
    place_changed = player_changed = false;
    load_at = now_ms() + 1000;
    if (had) {
        ui_library_changed();
        ui_say("Card removed");
    }
}

static void card_loaded(card_state_t state) {
    card_state = state;
    forget_book_files();
    looked = true;
    check_at = now_ms() + CHECK_MS;
    load_at = now_ms() + 2000;
    if (state == CARD_NONE) return;
    if (state != CARD_UNREADABLE) {
        // A setting changed on the Mac since last time wins; otherwise keep the player's own
        for (int i = 0; i < CARD_SETTINGS; i++)
            ui_load_setting((ui_setting_t)i, card.from_mac[i] >= 0 && (card.own[i] < 0 || card.from_mac[i] != card.seen[i])
                                                 ? card.from_mac[i] : card.own[i]);
        app_set_volume(card.volume >= 0 ? card.volume : volume);
        save_player();
    }
    if (state == CARD_READY) {
        printf("Card: %d shows, %d episodes, %d books\n", card.show_count, card.episode_count, card.book_count);
        uint64_t last = held_id ? held_id : card.current;
        for (int i = 0; last && i < card.episode_count && loaded == NOTHING; i++)
            if (card.episodes[i].id == last) load_episode(i);
        for (int i = 0; last && i < card.book_count && loaded == NOTHING; i++)
            if (card.books[i].id == last) load_book(i, card.books[i].position_s * 1000);
        if (held_id && loaded != NOTHING) {
            open_ms = held_ms;
            note_place(SAVE_SOON_MS);
        }
        held_id = 0;
    } else {
        printf("Card: %s\n", card_note());
    }
    ui_library_changed();
}

static const char *cannot_lend(void) {
    if (!platform_computer()) return "No computer found";
    return card_state == CARD_NONE ? "No card" : NULL;
}

bool app_mac_start(bool read_only) {
    if (lending != NOT_LENT) return true;
    if (cannot_lend()) return false;
    if (playing) app_play(false);
    app_stay_paused();
    lend_read_only = read_only;
    lending = LEND_SOON;
    computer_at = now_ms();
    return true;
}

void app_mac_stop(void) {
    if (lending == LEND_SOON) lending = NOT_LENT;
    if (lending == LENT) usb_card_stop();
}

// Once places and settings are saved, forgets what was on the card and hands it over
static void lend(void) {
    usb_card_start(player_spare_space(), lend_read_only);
    if (!player_job(usb_card_serve)) return;
    job = LENDING;
    lending = LENT;
    loaded = NOTHING;
    must_open = false;
    forget_book_files();
    card_state = CARD_NONE;
    looked = false;
    printf("The Mac can use the card now\n");
    ui_library_changed();
}

static void card_returned(bool good) {
    lending = NOT_LENT;
    load_at = now_ms();
    printf("The Mac is done with the card, %" PRIu32 " KB written\n", usb_card_written_kb());
    ui_say(!good ? "Card stopped working" : usb_card_ejected() ? "Synced and ejected" : "Disconnected");
}

// Starts reading a book's chapters or cover, if any are needed
static bool book_job(void) {
    if (card_state != CARD_READY || lending != NOT_LENT) return false;
    int book = loaded_book();
    if (book >= 0 && playing_chapters.book != book) {
        if (shown_chapters.book == book) { // no need to read them again
            playing_chapters = shown_chapters;
            shown_chapters.book = -1;
            if (playing) step_back();
            return false;
        }
        chapters_read = &playing_chapters;
    } else if (wanted_chapters >= 0 && !chapters_of(wanted_chapters)) {
        chapters_read = &shown_chapters;
        book = wanted_chapters;
    } else if (wanted_cover >= 0 && cover_book != wanted_cover && !must_open) {
        book_read = wanted_cover;
        cover_book = -1;
        if (!player_job(cover_job)) return false;
        job = READING_COVER;
        return true;
    } else {
        return false;
    }
    book_read = book;
    chapters_read->book = -1;
    if (!player_job(chapters_job)) return false;
    job = READING_CHAPTERS;
    return true;
}

static bool counted(void) { return card_space.total && card_space.counted == card_space.total; }

static void card_tick(void) {
    if (lending != NOT_LENT) {
        if (platform_computer()) computer_at = now_ms();
        else if (due(computer_at + COMPUTER_GONE_MS)) app_mac_stop();
    }
    if (player_busy()) return;
    int result = player_job_result();
    switch (job) {
    case LOADING: card_loaded((card_state_t)result); break;
    case LENDING: card_returned(result); break;
    case CHECKING:
    case SAVING_PLACE:
    case SAVING_PLAYER:
        check_at = now_ms() + CHECK_MS;
        if (!result) card_gone();
        break;
    case READING_CHAPTERS:
        chapters_read->book = book_read;
        if (playing) step_back();
        break;
    case READING_COVER:
        cover_book = book_read;
        cover_good = result;
        break;
    case COUNTING:
        count_at = now_ms() + (result ? COUNT_MS : CHECK_MS);
        if (!result) check_at = now_ms();
        break;
    default: break;
    }
    job = IDLE;
    do_requests();
    if (card_state == CARD_NONE && due(load_at)) {
        if (player_job(load_job)) job = LOADING;
    } else if (book_job()) {
        return;
    } else if (must_open && (loaded == CLIP || card_state == CARD_READY)) {
        if (player_open(open_loaded, loaded, open_ms)) {
            must_open = false;
            job = OPENING;
        }
    } else if (card_state == CARD_NONE) {
        return;
    } else if (place_changed && card_state == CARD_READY && (due(save_place_at) || lending != NOT_LENT)) {
        place_changed = false;
        if (player_job(place_job)) job = SAVING_PLACE;
    } else if (player_changed && card_state != CARD_UNREADABLE && card_state != CARD_EMPTY && (due(save_player_at) || lending != NOT_LENT)) {
        player_changed = false;
        if (write_player_text() && player_job(player_text_job)) job = SAVING_PLAYER;
    } else if (lending == LEND_SOON) {
        lend();
    } else if (due(check_at)) {
        if (player_job(check_job)) job = CHECKING;
    } else if (count_wanted && !counted() && due(count_at)) {
        if (player_job(count_job)) job = COUNTING;
    }
}

static void at_the_end(void) {
    printf("Finished\n");
    if (repeat) {
        player_seek(0);
        return;
    }
    int next = NOTHING;
    if (loaded_book() >= 0) {
        card.books[loaded_book()].finished = book_over = true;
    } else if (loaded >= 0) {
        const card_show_t *show = &card.shows[loaded_show];
        card.episodes[loaded].finished = true;
        for (int i = loaded + 1; i < show->first + show->count && next == NOTHING; i++)
            if (!card.episodes[i].finished) next = i;
    }
    player_seek(0);
    note_place(0);
    if (ui_setting(SET_AUTOPLAY) && ui_setting(SET_SLEEP) != SLEEP_CHAPTER && next != NOTHING) {
        load_episode(next);
        set_playing(true);
    } else {
        playing = false;
        update_sound();
    }
}

void app_tick(void) {
    static bool chiming, asked_about_failure;
    bool now = chime_at < CHIME_SAMPLES;
    if (chiming && !now) update_sound();
    chiming = now;
    first_time();
    card_tick();
    if (playing && sleep_at && due(sleep_at)) {
        printf("Sleep timer\n");
        app_play(false);
    }
    if (loaded == NOTHING) asked_about_failure = false;
    if (loaded == NOTHING || must_open || player_busy()) return;
    if (player_failed()) {
        if (loaded >= 0 && !asked_about_failure) { // is it the card, or only this episode?
            asked_about_failure = true;
            check_at = now_ms();
            return;
        }
        printf("This cannot be played\n");
        ui_say("Cannot play this");
        playing = asked_about_failure = false;
        loaded = NOTHING;
        ui_library_changed();
        update_sound();
    } else if (playing && player_ended()) {
        at_the_end();
    } else if (playing) {
        const card_chapters_t *c = chapters_of(loaded_book());
        if (c && ui_setting(SET_SLEEP) == SLEEP_CHAPTER) {
            int chapter = chapter_at(c, position_ms());
            if (!sleep_end) sleep_end = chapter + 1 < c->count ? c->list[chapter + 1].start_ms : UINT32_MAX;
            if (position_ms() >= sleep_end) {
                printf("End of the chapter\n");
                player_seek(sleep_end);
                app_play(false);
                return;
            }
        }
        note_place(SAVE_PLAYING_MS);
    }
}

void app_open(int number) {
    if (number < 1 || card_state != CARD_READY || number > card.episode_count) {
        printf("There is no episode %d. Type: episodes\n", number);
        return;
    }
    if (playing) app_play(false);
    load_episode(number - 1);
    app_play(true);
}

void app_open_book(int number) {
    if (number < 1 || card_state != CARD_READY || number > card.book_count) {
        printf("There is no book %d. Type: books\n", number);
        return;
    }
    if (playing) app_play(false);
    load_book(number - 1, card.books[number - 1].position_s * 1000);
    app_play(true);
}

void app_play_clip(void) {
    if (playing) app_play(false);
    if (lending != NOT_LENT) return; // its memory is in use
    load(CLIP, 0, 0);
    app_play(true);
}

const headphones_callbacks_t app_headphones = {next_audio, on_button, on_connected, on_volume};

// What the screens show

static int show_count(void) { return card_state == CARD_READY ? card.show_count : 0; }

static int episode_count(int show) { return show < show_count() ? card.shows[show].count : 0; }

static const char *show_title(int show) {
    if (loaded == CLIP && show < 0) return "Player test";
    return show >= 0 && show < show_count() ? card.text + card.shows[show].title : "";
}

static ui_episode_t episode(int show, int i) {
    static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static char date[16];
    if (show < 0) return (ui_episode_t){"Spoken test clip", "", length_ms() / 1000, 0, false};
    if (i < 0 || i >= episode_count(show)) return (ui_episode_t){"", "", 0, 0, false};
    const card_episode_t *e = &card.episodes[card.shows[show].first + i];
    static uint32_t counted;
    static int newest;
    if (counted != card.text_used) { // a new library
        counted = card.text_used;
        newest = 0;
        for (int k = 0; k < card.episode_count; k++)
            if (card.episodes[k].year > newest) newest = card.episodes[k].year;
    }
    date[0] = 0;
    if (e->year == newest && e->year) snprintf(date, sizeof date, "%s %d", months[e->month - 1], e->day);
    else if (e->year) snprintf(date, sizeof date, "%s %d", months[e->month - 1], e->year);
    return (ui_episode_t){card.text + e->title, date, e->length_s, e->position_s, e->finished};
}

static ui_playing_t now_playing(void) {
    bool podcast = from_card() && loaded_book() < 0;
    return (ui_playing_t){loaded != NOTHING, podcast ? loaded_show : -1,
                          podcast ? loaded - card.shows[loaded_show].first : 0, playing, position_ms(), length_ms(), volume,
                          loaded_book(), book_over};
}

static const char *play_or_pause(bool on) {
    if (on && loaded == NOTHING) return "Nothing playing";
    if (on && !headphones_connected()) {
        headphones_connect(0);
        return "No earbuds";
    }
    app_play(on);
    return NULL;
}

static const char *play_episode(int show, int i) {
    if (i < 0 || i >= episode_count(show)) return NULL;
    int index = card.shows[show].first + i;
    if (index != loaded) {
        if (playing) app_play(false); // notes the place in the old one
        load_episode(index);
    }
    return playing ? NULL : play_or_pause(true);
}

static int book_count(void) { return card_state == CARD_READY ? card.book_count : 0; }

static ui_book_t book(int i) {
    if (i < 0 || i >= book_count()) return (ui_book_t){"", "", "", "", 0, 0, false};
    const card_book_t *b = &card.books[i];
    return (ui_book_t){card.text + b->title, b->author ? card.text + b->author : "", b->series ? card.text + b->series : "",
                       b->number, b->length_s, b->position_s, b->finished};
}

static const char *play_book(int i, int chapter) {
    if (i < 0 || i >= book_count()) return NULL;
    const card_chapters_t *c = chapters_of(i);
    uint32_t to = c && chapter >= 0 && chapter < c->count ? c->list[chapter].start_ms : 0;
    if (loaded_book() != i) {
        if (playing) app_play(false);
        load_book(i, chapter < 0 ? card.books[i].position_s * 1000 : to);
        if (chapter >= 0) returning = false;
    } else if (chapter >= 0) {
        move_to(to);
    }
    return playing ? NULL : play_or_pause(true);
}

static int chapter_count(int i) {
    const card_chapters_t *c = chapters_of(i);
    if (!c) wanted_chapters = i;
    return c ? c->count : 0;
}

static ui_chapter_t chapter(int i, int number) {
    const card_chapters_t *c = chapters_of(i);
    if (!c || number < 0 || number >= c->count) return (ui_chapter_t){"", 0, 0};
    uint32_t start = c->list[number].start_ms, end = i < book_count() ? card.books[i].length_s * 1000 : start;
    if (number + 1 < c->count) end = c->list[number + 1].start_ms;
    return (ui_chapter_t){c->list[number].title, start, end > start ? end - start : 0};
}

static int chapter_now(int i) { // the one the place in a book is in
    const card_chapters_t *c = chapters_of(i);
    return !c ? 0 : chapter_at(c, i == loaded_book() ? position_ms() : card.books[i].position_s * 1000);
}

static void step_chapter(int step) {
    const card_chapters_t *c = chapters_of(loaded_book());
    if (!c) return;
    int now = chapter_at(c, position_ms());
    if (step < 0 && position_ms() - c->list[now].start_ms > INTO_CHAPTER_MS) step = 0;
    now += step;
    if (now < c->count) move_to(c->list[now < 0 ? 0 : now].start_ms);
}

static const uint16_t *book_cover(int i) {
    if (i >= 0) wanted_cover = i;
    return i >= 0 && cover_book == i && cover_good ? cover : NULL;
}

static ui_info_t info(void) {
    count_wanted = true;
    bool here = lending == NOT_LENT && card_state != CARD_NONE && card_state != CARD_UNREADABLE;
    uint64_t cluster = card_space.cluster_bytes;
    return (ui_info_t){here ? NULL : card_note(), (uint32_t)(card_space.total * cluster / 1000000),
                       (uint32_t)(card_space.free * cluster / 1000000),
                       here && card_space.total ? (int)((uint64_t)card_space.counted * 100 / card_space.total) : 0,
                       card_state == CARD_READY ? card.episode_count : 0, book_count(), platform_memory(), player_stats().gaps,
                       now_ms() / 1000, platform_built};
}

static const char *toggle(void) { return play_or_pause(!playing); }

static ui_earbuds_state_t earbuds_state(void) {
    switch (headphones_state()) {
    case HEADPHONES_SEARCHING: return EARBUDS_SEARCHING;
    case HEADPHONES_CONNECTING: return EARBUDS_CONNECTING;
    case HEADPHONES_PAIRING: return EARBUDS_PAIRING;
    case HEADPHONES_CONNECTED: return EARBUDS_CONNECTED;
    default: return EARBUDS_OFF;
    }
}

static void connect(int i) { headphones_connect(i + 1); }
static void forget(int i) { headphones_forget(i + 1); }
static void pair(int i) { headphones_pair(i + 1); }

static void disconnect(void) {
    headphones_disconnect();
    app_stay_paused();
}

static void stop_search(void) {
    if (!headphones_connected()) headphones_disconnect();
}

static const char *test_sound(void) {
    if (!headphones_connected()) return "No earbuds";
    app_chime();
    return "Playing a test";
}

static void setting_changed(ui_setting_t setting) {
    if (setting == SET_SLEEP) set_sleep();
    save_player();
}

static void sound_bars(bars_t *bars) { spectrum_update(bars, playing && !must_open, now_ms()); }

static const char *mac_start(void) {
    const char *trouble = cannot_lend();
    if (!trouble) app_mac_start(false);
    return trouble;
}

static ui_mac_t mac(void) {
    return (ui_mac_t){lending != NOT_LENT, lending == LENT && usb_card_used(), lending == LENT ? usb_card_written_kb() : 0};
}

const ui_host_t app_screens = {
    podcasts_note, show_count, show_title, episode_count, episode, now_playing, play_episode, toggle, app_skip, app_set_volume,
    earbuds_state, headphones_paired_count, headphones_paired_name, headphones_paired_connected, connect, disconnect, forget,
    headphones_find, stop_search, headphones_found_count, headphones_found_name, headphones_found_signal, pair,
    test_sound, setting_changed, sound_bars, starting, mac_start, mac, app_mac_stop,
    books_note, book_count, book, play_book, chapter_count, chapter, chapter_now, step_chapter, book_cover, info};

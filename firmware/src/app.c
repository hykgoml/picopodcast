#include "app.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "card.h"
#include "platform.h"
#include "player.h"

#define CHIME_SAMPLES (SAMPLE_RATE * 6 / 10)
#define SAVE_PLAYING_MS 30000 // how much of your place losing power can cost
#define SAVE_SOON_MS 2000     // after a change, in case there are more
#define CHECK_MS 3000         // between looks at an idle card
#define HANDLED_TAG 0x504F4452 // "PODR"

extern const uint8_t clip_start[], clip_end[]; // for testing without a card

// What is loaded: an episode's index in card.episodes, or one of these
#define NOTHING -1
#define CLIP -2
static int loaded = NOTHING, loaded_show;
static bool must_open; // loaded is not open yet; it will start at open_ms
static uint32_t open_ms;
static bool playing, repeat, resume_on_connect;
static uint32_t sleep_at; // when the sleep timer ends, or 0
static int volume = 70, chime_at = CHIME_SAMPLES;
static int32_t gain;

static uint32_t now_ms(void) { return platform_ms(); }
static bool due(uint32_t at) { return (int32_t)(now_ms() - at) >= 0; }

// The card. Only the second core touches it, one job at a time; see card_tick.

static card_state_t card_state = CARD_NONE;
static bool looked; // for a card, at least once
static enum { IDLE, LOADING, CHECKING, OPENING, SAVING_PLACE, SAVING_PLAYER } job;
static uint32_t load_at, check_at;
static bool place_changed, player_changed;
static uint32_t save_place_at, save_player_at;
static uint32_t handled[REQUESTS];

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
    return ms || loaded < 0 ? ms : card.episodes[loaded].length_s * 1000;
}

// Notes the place in memory. It reaches the card later.
static void note_place(uint32_t wait_ms) {
    if (loaded < 0 || card_state != CARD_READY) return;
    card_episode_t *e = &card.episodes[loaded];
    e->position_s = position_ms() / 1000;
    card.current = e->id;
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
    sleep_at = minutes ? (now_ms() + minutes * 60000) | 1 : 0;
}

static void load(int which, int show, uint32_t ms) {
    loaded = which;
    loaded_show = show;
    must_open = true;
    open_ms = ms;
}

static void load_episode(int index) {
    const card_episode_t *e = &card.episodes[index];
    int show = 0;
    while (show < card.show_count - 1 && index >= card.shows[show + 1].first) show++;
    load(index, show, e->length_s && e->position_s >= e->length_s ? 0 : e->position_s * 1000);
}

static void set_playing(bool on) {
    playing = on;
    printf("%s at ", on ? "Playing" : "Paused");
    print_time(position_ms());
    printf("\n");
    note_place(on ? SAVE_SOON_MS : 0);
    update_sound();
}

void app_play(bool on) {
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
    }
    set_playing(on);
}

static void move_to(uint32_t ms) {
    uint32_t length = length_ms();
    if (length && ms > length) ms = length;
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
    switch (card_state) {
    case CARD_READY: return NULL;
    case CARD_NONE: return looked ? "No card" : "Reading";
    case CARD_UNREADABLE: return "Card is not FAT32";
    case CARD_EMPTY: return "No podcasts yet";
    case CARD_VERSION: return "Player needs updating";
    default: return "Sync the card again";
    }
}

bool app_card_trouble(void) {
    return looked && card_state != CARD_READY && card_state != CARD_EMPTY && card_state != CARD_VERSION;
}

void app_print_status(void) {
    headphones_print_status();
    const char *note = card_note();
    if (note) printf("Card: %s\n", note);
    else printf("Card: %d shows, %d episodes%s\n", card.show_count, card.episode_count,
                card.cut_short ? " (there are more than fit)" : "");
    if (loaded >= 0) printf("Loaded: %s\n", card.text + card.episodes[loaded].title);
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

static source_t open_loaded(int which) {
    if (which == CLIP) return (source_t){read_clip, NULL, (uint32_t)(clip_end - clip_start)};
    return (source_t){card_read, NULL, card_open(which)};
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

static void card_gone(void) {
    if (card_state == CARD_READY) printf("The card was taken out or stopped working\n");
    if (loaded >= 0) {
        held_id = card.episodes[loaded].id;
        held_ms = position_ms();
        if (playing) {
            playing = false;
            update_sound();
        }
        loaded = NOTHING;
        must_open = false;
    }
    bool had = card_state != CARD_NONE;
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
        printf("Card: %d shows, %d episodes\n", card.show_count, card.episode_count);
        for (int i = 0; i < card.episode_count && loaded == NOTHING; i++)
            if (held_id ? card.episodes[i].id == held_id : card.current && card.episodes[i].id == card.current) {
                load_episode(i);
                if (held_id) {
                    open_ms = held_ms;
                    note_place(SAVE_SOON_MS);
                }
            }
        held_id = 0;
    } else {
        printf("Card: %s\n", card_note());
    }
    ui_library_changed();
}

static void card_tick(void) {
    if (player_busy()) return;
    int result = player_job_result();
    switch (job) {
    case LOADING: card_loaded((card_state_t)result); break;
    case CHECKING:
    case SAVING_PLACE:
    case SAVING_PLAYER:
        check_at = now_ms() + CHECK_MS;
        if (!result) card_gone();
        break;
    default: break;
    }
    job = IDLE;
    do_requests();
    if (card_state == CARD_NONE && due(load_at)) {
        if (player_job(load_job)) job = LOADING;
    } else if (must_open && (loaded == CLIP || card_state == CARD_READY)) {
        if (player_open(open_loaded, loaded, open_ms)) {
            must_open = false;
            job = OPENING;
        }
    } else if (card_state == CARD_NONE) {
        return;
    } else if (place_changed && card_state == CARD_READY && due(save_place_at)) {
        place_changed = false;
        if (player_job(place_job)) job = SAVING_PLACE;
    } else if (player_changed && card_state != CARD_UNREADABLE && card_state != CARD_EMPTY && due(save_player_at)) {
        player_changed = false;
        if (write_player_text() && player_job(player_text_job)) job = SAVING_PLAYER;
    } else if (due(check_at)) {
        if (player_job(check_job)) job = CHECKING;
    }
}

static void at_the_end(void) {
    printf("Finished\n");
    if (repeat) {
        player_seek(0);
        return;
    }
    int next = NOTHING;
    if (loaded >= 0) {
        const card_show_t *show = &card.shows[loaded_show];
        card.episodes[loaded].finished = true;
        for (int i = loaded + 1; i < show->first + show->count && next == NOTHING; i++)
            if (!card.episodes[i].finished) next = i;
    }
    player_seek(0);
    note_place(0);
    if (ui_setting(SET_AUTOPLAY) && next != NOTHING) {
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

void app_play_clip(void) {
    if (playing) app_play(false);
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
    bool from_card = loaded >= 0;
    return (ui_playing_t){loaded != NOTHING, from_card ? loaded_show : -1,
                          from_card ? loaded - card.shows[loaded_show].first : 0, playing, position_ms(), length_ms(), volume};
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

const ui_host_t app_screens = {
    card_note, show_count, show_title, episode_count, episode, now_playing, play_episode, toggle, app_skip, app_set_volume,
    earbuds_state, headphones_paired_count, headphones_paired_name, headphones_paired_connected, connect, disconnect, forget,
    headphones_find, stop_search, headphones_found_count, headphones_found_name, headphones_found_signal, pair,
    test_sound, setting_changed};

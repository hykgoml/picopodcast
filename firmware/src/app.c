#include "app.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "player.h"

#define CHIME_SAMPLES (SAMPLE_RATE * 6 / 10)

extern const uint8_t clip_start[], clip_end[]; // stands in for the card until it can be read

static bool playing, repeat, resume_on_connect, loaded, finished;
static uint32_t sleep_at; // when the sleep timer ends, or 0
static int volume = 70, chime_at = CHIME_SAMPLES;
static int32_t gain;

static size_t read_clip(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    size_t size = (size_t)(clip_end - clip_start);
    if (offset >= size) return 0;
    if (len > size - offset) len = size - offset;
    memcpy(to, clip_start + offset, len);
    return len;
}

static void set_gain(int percent) {
    volume = percent;
    gain = volume * volume * 32768 / 10000; // hearing is not linear
}

static void update_sound(void) { headphones_sound(playing || chime_at < CHIME_SAMPLES); }

static void print_time(uint32_t ms) { printf("%" PRIu32 ":%02" PRIu32, ms / 60000, ms / 1000 % 60); }

void app_set_volume(int percent) {
    int most = ui_setting(SET_MAX_VOLUME);
    set_gain(percent < 0 ? 0 : percent > most ? most : percent);
}

static void set_sleep(void) {
    uint32_t minutes = (uint32_t)ui_setting(SET_SLEEP);
    sleep_at = minutes ? (to_ms_since_boot(get_absolute_time()) + minutes * 60000) | 1 : 0;
}

void app_play(bool on) {
    if (on && !headphones_connected()) {
        printf("No headphones are connected. Type: connect\n");
        return;
    }
    if (on && player_ended()) player_seek(0);
    if (on) {
        loaded = true;
        finished = false;
        set_sleep();
    }
    playing = on;
    printf("%s at ", on ? "Playing" : "Paused");
    print_time(player_position_ms());
    printf("\n");
    update_sound();
}

void app_skip(int32_t ms) {
    int32_t to = (int32_t)player_position_ms() + ms;
    player_seek(to < 0 ? 0 : (uint32_t)to);
    printf("Moved to ");
    print_time(player_position_ms());
    printf("\n");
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
    } else if (playing) {
        player_read(out, samples);
    } else {
        memset(out, 0, (size_t)samples * sizeof *out);
    }
    for (int i = 0; i < samples; i++) out[i] = (int16_t)(out[i] * gain >> 15);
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
    if (connected) resume_on_connect = false;
}

void app_print_status(void) {
    headphones_print_status();
    printf("%s at ", playing ? "Playing" : "Paused");
    print_time(player_position_ms());
    printf(" of ");
    print_time(player_duration_ms());
    printf(", volume %d%%%s\n", volume, repeat ? ", repeating" : "");
    player_stats_t s = player_stats();
    printf("Decoder: %" PRIu32 " us per 26 ms, longest %" PRIu32 ", gaps %" PRIu32 ", spare stack %" PRIu32 "\n",
           s.average_us, s.longest_us, s.gaps, s.stack_free);
    printf("Running for ");
    print_time(to_ms_since_boot(get_absolute_time()));
    printf("\n");
}

void app_start_over(void) { player_seek(0); }
void app_stay_paused(void) { resume_on_connect = false; }

bool app_toggle_repeat(void) { return repeat = !repeat; }

void app_init(void) {
    set_gain(volume);
    if (!player_init(read_clip, NULL, (uint32_t)(clip_end - clip_start))) printf("! The clip cannot be played\n");
}

void app_tick(void) {
    static bool chiming;
    bool now = chime_at < CHIME_SAMPLES;
    if (chiming && !now) update_sound();
    chiming = now;
    if (playing && sleep_at && (int32_t)(to_ms_since_boot(get_absolute_time()) - sleep_at) >= 0) {
        printf("Sleep timer\n");
        app_play(false);
    }
    if (playing && player_ended()) {
        player_seek(0);
        if (!repeat) {
            printf("Finished\n");
            playing = false;
            finished = true;
            update_sound();
        }
    }
}

const headphones_callbacks_t app_headphones = {next_audio, on_button, on_connected};

// What the screens show

static int one(void) { return 1; }
static int one_episode(int show) { (void)show; return 1; }
static const char *show_title(int show) { (void)show; return "Player test"; }

static ui_episode_t episode(int show, int i) {
    (void)show;
    (void)i;
    return (ui_episode_t){"Spoken test clip", "Built in", player_duration_ms() / 1000,
                          loaded ? player_position_ms() / 1000 : 0, finished};
}

static ui_playing_t now_playing(void) {
    return (ui_playing_t){loaded, 0, 0, playing, player_position_ms(), player_duration_ms(), volume};
}

static const char *play_or_pause(bool on) {
    loaded = true;
    if (on && !headphones_connected()) {
        headphones_connect(0);
        return "No earbuds";
    }
    app_play(on);
    return NULL;
}

static const char *play_episode(int show, int i) {
    (void)show;
    (void)i;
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
}

const ui_host_t app_screens = {
    one, show_title, one_episode, episode, now_playing, play_episode, toggle, app_skip, app_set_volume,
    earbuds_state, headphones_paired_count, headphones_paired_name, headphones_paired_connected, connect, disconnect, forget,
    headphones_find, stop_search, headphones_found_count, headphones_found_name, headphones_found_signal, pair,
    test_sound, setting_changed};

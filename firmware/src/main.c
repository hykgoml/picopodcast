// Podcast player, stage 1: headphones and MP3 playback, controlled by typing over USB.
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "headphones.h"
#include "btstack.h"
#include "hardware/watchdog.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "player.h"

#define SKIP_BACK_MS 15000
#define SKIP_FORWARD_MS 30000
#define CHIME_SAMPLES (SAMPLE_RATE * 6 / 10)

extern const uint8_t clip_start[], clip_end[];

static bool playing, repeat, resume_on_connect;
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

static void set_volume(int percent) {
    volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    gain = volume * volume * 32768 / 10000; // hearing is not linear
}

static void update_sound(void) { headphones_sound(playing || chime_at < CHIME_SAMPLES); }

static void print_time(uint32_t ms) { printf("%" PRIu32 ":%02" PRIu32, ms / 60000, ms / 1000 % 60); }

static void set_playing(bool on) {
    if (on && !headphones_connected()) {
        printf("No headphones are connected. Type: connect\n");
        return;
    }
    if (on && player_ended()) player_seek(0);
    playing = on;
    printf("%s at ", on ? "Playing" : "Paused");
    print_time(player_position_ms());
    printf("\n");
    update_sound();
}

static void skip(int32_t ms) {
    int32_t to = (int32_t)player_position_ms() + ms;
    player_seek(to < 0 ? 0 : (uint32_t)to);
    printf("Moved to ");
    print_time(player_position_ms());
    printf("\n");
}

static void chime(void) {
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
    if (button == BUTTON_PLAY) set_playing(true);
    if (button == BUTTON_PAUSE) set_playing(false);
    if (button == BUTTON_FORWARD) skip(SKIP_FORWARD_MS);
    if (button == BUTTON_BACK) skip(-SKIP_BACK_MS);
}

static void on_connected(bool connected, bool newly_paired) {
    if (!connected) {
        resume_on_connect = playing;
        if (playing) set_playing(false);
    } else if (newly_paired) {
        chime();
    } else if (resume_on_connect) {
        set_playing(true);
    }
    if (connected) resume_on_connect = false;
}

static void print_status(void) {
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

static void print_help(void) {
    printf("find            search for headphones in pairing mode\n"
           "pair 1          pair with number 1 from the search\n"
           "list            show paired headphones\n"
           "connect [1]     connect to paired headphones\n"
           "disconnect\n"
           "forget 1 | all  forget paired headphones\n"
           "test            play a test sound\n"
           "play, pause, back, forward, start\n"
           "repeat          turn repeating on or off\n"
           "volume 70       0 to 100 (70 is normal)\n"
           "status, reboot\n");
}

static void run_command(char *line) {
    char *name = strtok(line, " ");
    char *argument = strtok(NULL, " ");
    int number = argument ? atoi(argument) : 0;
    if (!name) return;
#define IS(text) (strcmp(name, text) == 0)
    if (IS("find")) headphones_find();
    else if (IS("pair")) headphones_pair(number);
    else if (IS("list")) headphones_print_paired();
    else if (IS("connect")) headphones_connect(number);
    else if (IS("disconnect")) { resume_on_connect = false; headphones_disconnect(); }
    else if (IS("forget") && argument && (number > 0 || strcmp(argument, "all") == 0)) headphones_forget(number);
    else if (IS("test")) chime();
    else if (IS("play")) set_playing(true);
    else if (IS("pause")) set_playing(false);
    else if (IS("back")) skip(-SKIP_BACK_MS);
    else if (IS("forward")) skip(SKIP_FORWARD_MS);
    else if (IS("start")) player_seek(0);
    else if (IS("repeat")) { repeat = !repeat; printf("Repeat is %s\n", repeat ? "on" : "off"); }
    else if (IS("volume") && argument) { set_volume(number); printf("Volume %d%%\n", volume); }
    else if (IS("status")) print_status();
    else if (IS("reboot")) { printf("Restarting\n"); sleep_ms(50); watchdog_reboot(0, 0, 10); }
    else print_help();
#undef IS
}

static void read_keyboard(void) {
    static char line[40];
    static size_t used;
    for (int c; (c = getchar_timeout_us(0)) >= 0;) {
        if (c == '\r' || c == '\n') {
            if (used == 0) continue;
            printf("\n");
            line[used] = 0;
            used = 0;
            run_command(line);
        } else if ((c == 8 || c == 127) && used > 0) {
            used--;
            printf("\b \b");
        } else if (c >= 32 && c < 127 && used < sizeof line - 1) {
            line[used++] = (char)c;
            putchar(c);
        }
    }
}

static void tick(btstack_timer_source_t *timer) {
    btstack_run_loop_set_timer(timer, 20);
    btstack_run_loop_add_timer(timer);
    read_keyboard();
    static bool chiming;
    bool now = chime_at < CHIME_SAMPLES;
    if (chiming && !now) update_sound();
    chiming = now;
    if (playing && player_ended()) {
        player_seek(0);
        if (!repeat) {
            printf("Finished\n");
            playing = false;
            update_sound();
        }
    }
}

int main(void) {
    stdio_init_all();
    set_volume(volume);
    if (cyw43_arch_init()) panic("the wireless chip did not start");
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1);
    if (!player_init(read_clip, NULL, (uint32_t)(clip_end - clip_start))) printf("! The clip cannot be played\n");
    static const headphones_callbacks_t callbacks = {next_audio, on_button, on_connected};
    headphones_start(&callbacks);
    static btstack_timer_source_t timer;
    btstack_run_loop_set_timer_handler(&timer, tick);
    btstack_run_loop_set_timer(&timer, 20);
    btstack_run_loop_add_timer(&timer);
    btstack_run_loop_execute();
}

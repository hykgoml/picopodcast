// Starts the player, runs the screen and buttons, and accepts typed commands over USB.
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "btstack.h"
#include "display.h"
#include "gfx.h"
#include "hardware/watchdog.h"
#include "light.h"
#include "logo.h"
#include "pico/cyw43_arch.h"
#include "pico/stdlib.h"
#include "platform.h"
#include "spectrum.h"

static uint32_t draws, draw_us, longest_draw_us;
static const char key_names[] = "abxy+-";
static uint32_t typed_until[KEYS]; // keys held down by typing
static light_t light_shown;
static uint32_t light_test_at; // when the light test began, or 0

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

static void print_status(void) {
    printf("Built %s, free memory: %" PRIu32 " bytes\n", platform_built, platform_memory());
    app_print_status();
    printf("Screen: %s, drawn %" PRIu32 " times, last %" PRIu32 " us, longest %" PRIu32 "\n",
           ui_awake() ? "on" : "off", draws, draw_us, longest_draw_us);
    static const char *const colors[LIGHTS] = {"off", "blue", "green", "orange"};
    printf("Status light: %s right now, setting %d\n", colors[light_shown], ui_setting(SET_LIGHT));
}

// Prints the screen as runs of one color, for checking it without a display.
static void print_screen(void) {
    printf("SCREEN");
    for (int i = 0, run; i < SCREEN_W * SCREEN_H; i += run) {
        for (run = 1; i + run < SCREEN_W * SCREEN_H && gfx_screen[i + run] == gfx_screen[i];) run++;
        printf(" %x*%x", run, gfx_screen[i]);
    }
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
           "episodes        list what is on the card\n"
           "open 1          play an episode from that list\n"
           "books, book 1   list the books, or play one\n"
           "clip            play the built-in test\n"
           "repeat          turn repeating on or off\n"
           "volume 70       0 to 100 (70 is normal)\n"
           "key a [700]     press a, b, x, y, + or -, for so many ms\n"
           "screen          print the picture on the screen\n"
           "light           show each color of the status light\n"
           "delay 200       how many ms the sound bars wait for the earbuds\n"
           "mac [look]      let the Mac use the card, or only look at it; mac stop ends it\n"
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
    else if (IS("disconnect")) { headphones_disconnect(); app_stay_paused(); }
    else if (IS("forget") && argument && (number > 0 || strcmp(argument, "all") == 0)) headphones_forget(number);
    else if (IS("test")) app_chime();
    else if (IS("episodes")) app_print_episodes();
    else if (IS("open")) app_open(number);
    else if (IS("books")) app_print_books();
    else if (IS("book")) app_open_book(number);
    else if (IS("chapter")) app_screens.step_chapter(number);
    else if (IS("clip")) app_play_clip();
    else if (IS("play")) app_play(true);
    else if (IS("pause")) app_play(false);
    else if (IS("back")) app_skip(-ui_setting(SET_SKIP_BACK) * 1000);
    else if (IS("forward")) app_skip(ui_setting(SET_SKIP_FORWARD) * 1000);
    else if (IS("start")) app_start_over();
    else if (IS("repeat")) printf("Repeat is %s\n", app_toggle_repeat() ? "on" : "off");
    else if (IS("volume") && argument) { app_set_volume(number); printf("Volume %d%%\n", app_screens.playing().volume); }
    else if (IS("key") && argument && strchr(key_names, argument[0])) {
        char *length = strtok(NULL, " ");
        typed_until[strchr(key_names, argument[0]) - key_names] = now_ms() + (length ? (uint32_t)atoi(length) : 60);
    }
    else if (IS("screen")) print_screen();
    else if (IS("light")) { light_test_at = now_ms(); printf("Blue, green, orange\n"); }
    else if (IS("delay") && argument) printf("Sound bars wait %d ms\n", spectrum_set_delay(number));
    else if (IS("mac") && argument && strcmp(argument, "stop") == 0) app_mac_stop();
    else if (IS("mac")) { if (!app_mac_start(argument != NULL)) printf("There is no card or no computer\n"); }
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

static void run_buttons(void) {
    static uint8_t steady[KEYS];
    static bool down[KEYS];
    for (int key = 0; key < KEYS; key++) {
        bool pressed = display_button(key) || now_ms() < typed_until[key];
        // Contacts bounce, so act once a change has lasted for two looks
        steady[key] = pressed == down[key] ? 0 : steady[key] + 1;
        if (steady[key] < 2) continue;
        steady[key] = 0;
        down[key] = pressed;
        ui_key((ui_key_t)key, pressed, now_ms());
    }
}

static void run_screen(void) {
    static int lit = -1;
    if (display_busy()) return;
    uint32_t began = time_us_32();
    bool drawn = ui_update(now_ms());
    int light = ui_brightness();
    if (drawn) {
        draw_us = time_us_32() - began;
        if (draw_us > longest_draw_us) longest_draw_us = draw_us;
        draws++;
        display_send();
    } else if (light != lit) { // after the picture, so that an old one is never lit
        display_light(light);
        lit = light;
    }
}

static void run_light(void) {
    ui_earbuds_state_t earbuds = app_screens.earbuds_state();
    light_facts_t facts = {app_card_trouble(), earbuds != EARBUDS_OFF && earbuds != EARBUDS_CONNECTED,
                           earbuds == EARBUDS_CONNECTED, app_screens.playing().playing, ui_awake()};
    int level = ui_setting(SET_LIGHT);
    light_shown = light_now(facts, now_ms());
    if (light_test_at) { // two seconds of each color, even if the light is turned off
        uint32_t step = (now_ms() - light_test_at) / 2000;
        if (step < LIGHTS - 1) light_shown = (light_t)(step + 1), level = level ? level : 1;
        else light_test_at = 0;
    }
    display_led(light_shown, level);
}

static void tick(btstack_timer_source_t *timer) {
    btstack_run_loop_set_timer(timer, 20);
    btstack_run_loop_add_timer(timer);
    read_keyboard();
    app_tick();
    run_buttons();
    run_screen();
    run_light();
}

int main(void) {
    stdio_init_all();
    display_init();
    logo_draw(0, true, false); // plain background, so that no noise shows
    display_send();
    if (cyw43_arch_init()) panic("the wireless chip did not start");
    app_init();
    headphones_start(&app_headphones);
    ui_start(&app_screens, now_ms());
    ui_splash();
    static btstack_timer_source_t timer;
    btstack_run_loop_set_timer_handler(&timer, tick);
    btstack_run_loop_set_timer(&timer, 20);
    btstack_run_loop_add_timer(&timer);
    btstack_run_loop_execute();
}

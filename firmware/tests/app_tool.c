// The whole player except its hardware: real screens, logic and card code, a pretend
// card and earbuds, and one core doing the work of two. tests/test_card.py runs it.
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app.h"
#include "card.h"
#include "fake_card.h"
#include "platform.h"
#include "player.h"
#include "usb_card.h"

const uint8_t clip_start[1], clip_end[1];

// The Pico

static uint32_t clock_now = 1000;
uint32_t platform_ms(void) { return clock_now; }
static uint32_t flash[8];
static int flash_size, flash_writes;
bool platform_load(uint32_t tag, void *to, int size) {
    (void)tag;
    if (size != flash_size) return false;
    memcpy(to, flash, (size_t)size);
    return true;
}
void platform_save(uint32_t tag, const void *from, int size) {
    (void)tag;
    memcpy(flash, from, (size_t)size);
    flash_size = size;
    flash_writes++;
}

// The second core: does its task when time passes

static decoder_t decoder;
static source_t source, (*opener)(int);
static int (*job)(void);
static int which, result;
static uint32_t start, base, taken;
static bool busy, playable, failed, ended;
static int16_t pcm[DECODER_MAX_SAMPLES];
static int have, used;

static size_t read_source(void *context, uint32_t offset, uint8_t *to, size_t len) {
    size_t got = source.read(source.context, offset, to, len);
    (void)context;
    if (!got) failed = true;
    return got;
}
void player_start(void) {}
bool player_busy(void) { return busy; }
int player_job_result(void) { return result; }
static void seek(uint32_t ms) {
    base = ms;
    taken = 0;
    have = used = 0;
    ended = false;
}
bool player_open(source_t (*open)(int), int index, uint32_t ms) {
    if (busy) return false;
    opener = open, job = NULL, which = index, start = ms, busy = true;
    seek(ms);
    return true;
}
bool player_job(int (*what)(void)) {
    if (busy) return false;
    job = what, busy = true;
    return true;
}
static bool working;
static void second_core(void) {
    if (!busy || working) return;
    working = true;
    if (job) {
        result = job();
    } else {
        failed = false;
        source = opener(which);
        playable = source.size && decoder_open(&decoder, read_source, NULL, source.size);
        if (playable) decoder_seek(&decoder, start);
        else failed = true;
    }
    busy = working = false;
}
uint8_t *player_spare_space(void) {
    static uint8_t space[USB_CARD_SPACE];
    return space;
}
int player_read(int16_t *out, int samples) {
    memset(out, 0, (size_t)samples * 2);
    if (!playable || (busy && !job)) return 0;
    int done = 0;
    while (done < samples && !ended) {
        if (used == have) {
            have = decoder_next(&decoder, pcm);
            used = 0;
            if (!have) ended = true;
        } else out[done++] = pcm[used++];
    }
    taken += (uint32_t)done;
    return done;
}
void player_seek(uint32_t ms) {
    seek(ms);
    if (playable) decoder_seek(&decoder, ms);
}
bool player_ended(void) { return ended && !(busy && !job); }
bool player_failed(void) { return failed && !(busy && !job); }
uint32_t player_position_ms(void) { return base + (uint32_t)((uint64_t)taken * 1000 / SAMPLE_RATE); }
uint32_t player_duration_ms(void) { return playable && !(busy && !job) ? decoder_duration_ms(&decoder) : 0; }
player_stats_t player_stats(void) { return (player_stats_t){0}; }

// The earbuds

static int paired = 1, forgotten, searches;
static bool connected = true, searching;
bool headphones_ready(void) { return clock_now > 1500; }
bool headphones_connected(void) { return connected; }
void headphones_sound(bool on) { (void)on; }
headphones_state_t headphones_state(void) { return searching ? HEADPHONES_SEARCHING : connected ? HEADPHONES_CONNECTED : HEADPHONES_OFF; }
int headphones_paired_count(void) { return paired; }
const char *headphones_paired_name(int i) { (void)i; return "EarFun Free 2S"; }
bool headphones_paired_connected(int i) { (void)i; return connected; }
bool headphones_paired_working(int i) { (void)i; return true; }
int headphones_found_count(void) { return 0; }
const char *headphones_found_name(int i) { (void)i; return ""; }
int headphones_found_signal(int i) { (void)i; return 0; }
void headphones_find(void) { searching = true; connected = false; searches++; }
void headphones_pair(int i) { (void)i; }
void headphones_connect(int i) { (void)i; }
void headphones_disconnect(void) { searching = connected = false; }
void headphones_forget(int i) { assert(i == 0); paired = 0; connected = false; forgotten++; }
void headphones_print_status(void) {}
static int sent_volume = -1;
static bool takes_volume;
void headphones_set_volume(int percent) { sent_volume = percent; }
bool headphones_volume_works(void) { return takes_volume; }

static int loudest(void) { // of the next 5 seconds of sound, on the earbuds' side
    static int16_t sound[882];
    int most = 0;
    for (int i = 0; i < 250; i++) {
        clock_now += 20;
        app_tick();
        app_headphones.audio(sound, 882);
        second_core();
        for (int k = 0; k < 882; k++) if (abs(sound[k]) > most) most = abs(sound[k]);
    }
    return most;
}

static void wait_ms(uint32_t ms) {
    static int16_t sound[882];
    for (uint32_t i = 0; i < ms; i += 20) {
        clock_now += 20;
        app_tick();
        ui_update(clock_now);
        if (connected) app_headphones.audio(sound, 882);
        second_core();
    }
}

static void press(const char *keys) {
    for (; *keys; keys++) {
        ui_key_t key = (ui_key_t)(strchr("ABXY+-", *keys) - "ABXY+-");
        ui_key(key, true, clock_now);
        wait_ms(60);
        ui_key(key, false, clock_now);
        wait_ms(60);
    }
}

// The Mac at the other end of the cable. It turns one image into another, a request at a
// time, whenever the second core rests; then it ends the session in one of several ways.

static bool computer = true;
static FILE *mac_old, *mac_new; // the card as the Mac was given it, and as it leaves it
static const char *image_name;
static const char *mac_end = "eject";
static uint32_t mac_reads, mac_writes, mac_asked_again;

uint32_t platform_memory(void) { return 50000; }
const char *const platform_built = "Dec 25 2026 14:02:33";
bool platform_computer(void) { return computer; }

static void remember_card(void) {
    static uint8_t some[65536];
    char name[1000];
    snprintf(name, sizeof name, "%s.lent", image_name);
    FILE *from = fopen(image_name, "rb");
    mac_old = fopen(name, "w+b");
    assert(from && mac_old);
    for (size_t got; (got = fread(some, 1, sizeof some, from)) > 0;) fwrite(some, 1, got, mac_old);
    fclose(from);
}

static void sector_of(FILE *image, uint32_t sector, uint8_t *to, uint32_t count) {
    fseek(image, (long)sector * 512, SEEK_SET);
    assert(fread(to, 512, count, image) == count);
}

void platform_idle(void) {
    static enum { LOOKING, JUMPING, WRITING, CHECKING, DONE } stage;
    static uint32_t sector, jumps;
    static uint8_t got[4096], want[4096];
    uint32_t size = usb_card_sectors(), count = size - sector < 8 ? size - sector : 8;
    clock_now++;
    if (!mac_new) {
        clock_now += 19;
        app_tick();
        ui_update(clock_now);
        if (!usb_card_open()) return;
        stage = DONE;
    }
    if (!mac_old && mac_new) remember_card();
    if (stage == LOOKING || stage == JUMPING || stage == CHECKING) { // is everything as it should be?
        FILE *right = stage == CHECKING ? mac_new : mac_old;
        if (stage == JUMPING) count = 1 + jumps % 8;
        int32_t bytes = usb_card_read(sector, got, count * 512);
        if (bytes == 0) mac_asked_again++;
        if (bytes < 0) { printf("mac read failed\n"); stage = DONE; mac_end = "unplug"; return; }
        sector_of(right, sector, want, (uint32_t)bytes / 512);
        assert(memcmp(got, want, (size_t)bytes) == 0);
        mac_reads += (uint32_t)bytes / 512;
        if (stage == JUMPING) {
            if (bytes) sector = (uint32_t)rand() % (size - 8), jumps++;
            if (jumps == 500) sector = 0, stage = WRITING;
        } else {
            sector += (uint32_t)bytes / 512;
            if (sector >= (stage == LOOKING ? 20000 : size)) sector = 0, stage = stage == LOOKING ? JUMPING : DONE;
        }
    } else if (stage == WRITING) {
        static uint32_t have;
        while (!have && sector < size) { // the next few sectors that differ
            count = size - sector < 8 ? size - sector : 8;
            sector_of(mac_old, sector, got, count);
            sector_of(mac_new, sector, want, count);
            if (memcmp(got, want, count * 512)) have = count;
            else sector += count;
        }
        if (!have) {
            sector = 0;
            stage = CHECKING;
            return;
        }
        int32_t bytes = usb_card_write(sector, want, have * 512);
        if (bytes < 0) { printf("mac write failed\n"); stage = DONE; mac_end = "unplug"; return; }
        memmove(want, want + bytes, sizeof want - (size_t)bytes);
        sector += (uint32_t)bytes / 512;
        have -= (uint32_t)bytes / 512;
        mac_writes += (uint32_t)bytes / 512;
    } else if (!strcmp(mac_end, "eject")) {
        if (usb_card_stored()) usb_card_eject();
    } else if (!strcmp(mac_end, "unplug")) {
        computer = false;
        clock_now += 20;
        app_tick();
    } else if (!strcmp(mac_end, "stop")) {
        press("B");
        assert(usb_card_open()); // only a warning so far
        press("B");
    }
}

int main(int count, char **words) {
    fake_open(image_name = words[1]);
    app_init();
    ui_start(&app_screens, clock_now);
    for (int i = 2; i < count; i++) {
        const char *word = words[i];
        if (!strcmp(word, "wait")) wait_ms((uint32_t)atoi(words[++i]));
        else if (!strcmp(word, "press")) press(words[++i]);
        else if (!strcmp(word, "flash")) { // what an earlier run handled
            for (int k = 0; k < 3; k++) flash[k] = (uint32_t)atoi(words[++i]);
            flash_size = 12;
        }
        else if (!strcmp(word, "unpaired")) paired = 0, connected = false;
        else if (!strcmp(word, "off")) { connected = false; app_headphones.connected(false, false); }
        else if (!strcmp(word, "on")) { connected = true; app_headphones.connected(true, false); }
        else if (!strcmp(word, "linked")) takes_volume = true;
        else if (!strcmp(word, "touch")) app_headphones.volume(atoi(words[++i])); // volume changed on the earbuds
        else if (!strcmp(word, "sent")) printf("sent %d loudest %d\n", sent_volume, loudest());
        else if (!strcmp(word, "pull")) fake.present = false;
        else if (!strcmp(word, "insert")) { fake.present = true; fake_power(); }
        else if (!strcmp(word, "setting")) { // number, value
            int which_setting = atoi(words[++i]);
            ui_load_setting((ui_setting_t)which_setting, atoi(words[++i]));
            app_screens.setting_changed((ui_setting_t)which_setting);
        }
        else if (!strcmp(word, "alone")) computer = false; // no computer on the cable
        else if (!strcmp(word, "mac")) { // the image it makes, and how it ends
            mac_new = fopen(words[++i], "rb");
            assert(mac_new);
            mac_end = words[++i];
        }
        else if (!strcmp(word, "mistakes")) fake.mistakes = atoi(words[++i]);
        else if (!strcmp(word, "cut")) fake.cut_after = atoi(words[++i]);
        else if (!strcmp(word, "chapter")) app_screens.step_chapter(atoi(words[++i]));
        else if (!strcmp(word, "look")) app_mac_start(true);
        else if (!strcmp(word, "macdid")) printf("macdid read %" PRIu32 " wrote %" PRIu32 " again %" PRIu32 "\n", mac_reads, mac_writes, mac_asked_again);
        else if (!strcmp(word, "now")) {
            ui_playing_t p = app_screens.playing();
            const char *note = app_screens.card_note();
            if (p.book >= 0) {
                ui_chapter_t c = app_screens.chapter(p.book, app_screens.chapter_now(p.book));
                printf("now book|%s|%s|%s|%" PRIu32 " of %" PRIu32 "|%s\n", app_screens.book(p.book).title, c.title,
                       p.playing ? "playing" : "paused", p.position_ms / 1000, p.length_ms / 1000, p.book_over ? "over" : "-");
                continue;
            }
            printf("now %s|%s|%s|%" PRIu32 " of %" PRIu32 "|vol %d|%s\n",
                   p.loaded ? app_screens.show_title(p.show) : "-",
                   p.loaded ? app_screens.episode(p.show, p.episode).title : "-", p.playing ? "playing" : "paused",
                   p.position_ms / 1000, p.length_ms / 1000, p.volume, note ? note : "ready");
        }
        else if (!strcmp(word, "info")) {
            ui_info_t n = app_screens.info();
            printf("extra info %s %" PRIu32 " of %" PRIu32 " MB, %d%%, %d and %d\n", n.card_note ? n.card_note : "-", n.free_mb, n.card_mb,
                   n.counted, n.episodes, n.books);
        }
        else if (!strcmp(word, "extra"))
            printf("extra forgotten %d searches %d flash %" PRIu32 " %" PRIu32 " %" PRIu32 " written %d cardwrites %" PRIu32
                   " back %d max %d\n", forgotten, searches, flash[0], flash[1], flash[2], flash_writes, fake.writes,
                   ui_setting(SET_SKIP_BACK), ui_setting(SET_MAX_VOLUME));
        else { printf("? %s\n", word); return 1; }
    }
    return 0;
}

#include "player.h"
#include <string.h>
#include "hardware/sync.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "usb_card.h"

#define RING 16384u // samples, about 0.37 s; a power of two
#define STACK_WORDS 8192
#define STACK_MARK 0xA5A5A5A5u

static decoder_t decoder;
static int16_t ring[RING];
static uint32_t stack[STACK_WORDS];

// Written by the decoding core
static volatile uint32_t written, seeks_done;
static_assert(sizeof ring >= USB_CARD_SPACE, "the USB drive borrows it");
static volatile bool at_end, playable, failed;
static volatile uint32_t tasks_done, duration_ms, longest_job_us;
static volatile int job_result;
static volatile uint32_t frames, longest_us;
static volatile uint32_t total_us;
// Written by the main core. While seeks_asked != seeks_done the ring belongs to the decoding core.
static volatile uint32_t taken, seeks_asked, seek_ms, tasks_asked;

static uint32_t base_ms, gaps;
static bool opening; // the last task was to open something
static bool dry;

static struct {
    source_t (*open)(int which);
    int which;
    uint32_t start_ms;
    int (*job)(void);
} task;

static source_t source;

static size_t read_source(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    size_t got = source.read(source.context, offset, to, len);
    if (got == 0 && len > 0) failed = true; // only asked for what should be there
    return got;
}

static void run_task(void) {
    if (task.job) {
        uint32_t began = time_us_32();
        job_result = task.job();
        uint32_t took = time_us_32() - began;
        if (took > longest_job_us && task.job != usb_card_serve) longest_job_us = took; // that one lasts for minutes
        return;
    }
    failed = false;
    source = task.open(task.which);
    playable = source.size > 0 && decoder_open(&decoder, read_source, NULL, source.size);
    if (playable) {
        duration_ms = decoder_duration_ms(&decoder);
        decoder_seek(&decoder, task.start_ms);
    } else {
        failed = true;
    }
    written = taken;
    at_end = false;
}

static void decode_forever(void) {
    flash_safe_execute_core_init(); // lets the main core pause this one to write to flash
    static int16_t pcm[DECODER_MAX_SAMPLES];
    for (;;) {
        uint32_t asked = tasks_asked;
        if (asked != tasks_done) {
            __dmb();
            run_task();
            __dmb();
            tasks_done = asked;
        }
        asked = seeks_asked;
        if (asked != seeks_done) {
            __dmb();
            if (playable) decoder_seek(&decoder, seek_ms);
            written = taken;
            at_end = false;
            __dmb();
            seeks_done = asked;
        }
        if (!playable || at_end || RING - (written - taken) < DECODER_MAX_SAMPLES) {
            sleep_us(500);
            continue;
        }
        uint32_t began = time_us_32();
        int samples = decoder_next(&decoder, pcm);
        uint32_t took = time_us_32() - began;
        if (samples == 0) {
            __dmb();
            at_end = true;
            continue;
        }
        frames++;
        total_us += took;
        if (took > longest_us) longest_us = took;
        uint32_t at = written;
        for (int i = 0; i < samples; i++) ring[(at + (uint32_t)i) % RING] = pcm[i];
        __dmb();
        written = at + (uint32_t)samples;
    }
}

void player_start(void) {
    for (int i = 0; i < STACK_WORDS; i++) stack[i] = STACK_MARK;
    multicore_launch_core1_with_stack(decode_forever, stack, sizeof stack);
}

bool player_busy(void) { return tasks_asked != tasks_done; }

int player_job_result(void) {
    __dmb();
    return job_result;
}

// Whether something is open and the ring belongs to this core
static bool settled(void) { return !(opening && player_busy()) && seeks_asked == seeks_done; }

// Samples handed out since the last seek
static uint32_t seek_taken;

static void restart_at(uint32_t ms) {
    base_ms = ms;
    seek_taken = taken;
    dry = true; // the pause that follows is expected
}

bool player_open(source_t (*open)(int which), int which, uint32_t start_ms) {
    if (player_busy()) return false;
    task.open = open;
    task.which = which;
    task.start_ms = start_ms;
    task.job = NULL;
    duration_ms = 0;
    opening = true;
    restart_at(start_ms);
    __dmb();
    tasks_asked++;
    return true;
}

bool player_job(int (*job)(void)) {
    if (player_busy()) return false;
    task.job = job;
    opening = false;
    __dmb();
    tasks_asked++;
    return true;
}

uint8_t *player_spare_space(void) { return (uint8_t *)ring; }

int player_read(int16_t *out, int samples) {
    int count = 0;
    if (settled()) {
        __dmb();
        bool ended = at_end; // read before written, so a late last frame is not missed
        __dmb();
        uint32_t available = written - taken;
        count = available < (uint32_t)samples ? (int)available : samples;
        __dmb();
        for (int i = 0; i < count; i++) out[i] = ring[(taken + (uint32_t)i) % RING];
        __dmb();
        taken += (uint32_t)count;
        if (count < samples && !ended && !dry) gaps++;
        dry = count < samples;
    }
    memset(out + count, 0, (size_t)(samples - count) * sizeof *out);
    return count;
}

void player_seek(uint32_t ms) {
    if (duration_ms && ms > duration_ms) ms = duration_ms;
    restart_at(ms);
    seek_ms = ms;
    __dmb();
    seeks_asked++;
}

bool player_ended(void) {
    if (!settled()) return false;
    __dmb();
    bool ended = at_end;
    __dmb();
    return ended && written == taken;
}

bool player_failed(void) { return settled() && failed; }

uint32_t player_position_ms(void) {
    uint32_t ms = base_ms + (uint32_t)((uint64_t)(taken - seek_taken) * 1000 / SAMPLE_RATE);
    return duration_ms && ms > duration_ms ? duration_ms : ms;
}

uint32_t player_duration_ms(void) { return duration_ms; }

player_stats_t player_stats(void) {
    uint32_t unused = 0;
    while (unused < STACK_WORDS && stack[unused] == STACK_MARK) unused++;
    return (player_stats_t){.gaps = gaps, .frames = frames, .longest_us = longest_us,
                            .longest_job_us = longest_job_us,
                            .average_us = frames ? total_us / frames : 0, .stack_free = unused * 4};
}

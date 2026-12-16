#include "player.h"
#include <string.h>
#include "hardware/sync.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#define RING 16384u // samples, about 0.37 s; a power of two
#define STACK_WORDS 8192
#define STACK_MARK 0xA5A5A5A5u

static decoder_t decoder;
static int16_t ring[RING];
static uint32_t stack[STACK_WORDS];

// Written by the decoding core
static volatile uint32_t written, seeks_done;
static volatile bool at_end, ready, playable;
static volatile uint32_t frames, longest_us;
static volatile uint32_t total_us;
// Written by the main core. While seeks_asked != seeks_done the ring belongs to the decoding core.
static volatile uint32_t taken, seeks_asked, seek_ms;

static uint32_t base_ms, duration_ms, gaps;
static bool dry;

static struct {
    read_fn read;
    void *context;
    uint32_t size;
} source;

static void decode_forever(void) {
    flash_safe_execute_core_init(); // lets the main core pause this one to write to flash
    playable = decoder_open(&decoder, source.read, source.context, source.size);
    __dmb();
    ready = true;
    static int16_t pcm[DECODER_MAX_SAMPLES];
    for (;;) {
        uint32_t asked = seeks_asked;
        if (asked != seeks_done) {
            __dmb();
            decoder_seek(&decoder, seek_ms);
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

bool player_init(read_fn read, void *context, uint32_t size) {
    source.read = read;
    source.context = context;
    source.size = size;
    for (int i = 0; i < STACK_WORDS; i++) stack[i] = STACK_MARK;
    multicore_launch_core1_with_stack(decode_forever, stack, sizeof stack);
    while (!ready) sleep_ms(1);
    __dmb();
    if (playable) duration_ms = decoder_duration_ms(&decoder);
    return playable;
}

int player_read(int16_t *out, int samples) {
    int count = 0;
    if (seeks_asked == seeks_done) {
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

// Samples handed out since the last seek
static uint32_t seek_taken;

void player_seek(uint32_t ms) {
    if (ms > duration_ms) ms = duration_ms;
    base_ms = ms;
    seek_ms = ms;
    seek_taken = taken;
    dry = true; // the pause while seeking is expected
    __dmb();
    seeks_asked++;
}

bool player_ended(void) {
    if (seeks_asked != seeks_done) return false;
    bool ended = at_end;
    __dmb();
    return ended && written == taken;
}

uint32_t player_position_ms(void) {
    uint32_t ms = base_ms + (uint32_t)((uint64_t)(taken - seek_taken) * 1000 / SAMPLE_RATE);
    return ms < duration_ms ? ms : duration_ms;
}

uint32_t player_duration_ms(void) { return duration_ms; }

player_stats_t player_stats(void) {
    uint32_t unused = 0;
    while (unused < STACK_WORDS && stack[unused] == STACK_MARK) unused++;
    return (player_stats_t){.gaps = gaps, .frames = frames, .longest_us = longest_us,
                            .average_us = frames ? total_us / frames : 0, .stack_free = unused * 4};
}

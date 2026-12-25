// Runs on the Mac: checks the parts that do not need the hardware.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "decoder.h"
#include "known.h"
#include "light.h"
#include "spectrum.h"

static uint8_t *file;
static uint32_t file_size;

static size_t read_file(void *context, uint32_t offset, uint8_t *to, size_t len) {
    (void)context;
    if (offset >= file_size) return 0;
    if (len > 700) len = 700; // short reads are allowed
    if (len > file_size - offset) len = file_size - offset;
    memcpy(to, file + offset, len);
    return len;
}

static uint8_t *load(const char *path, uint32_t *size) {
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    *size = (uint32_t)ftell(f);
    rewind(f);
    uint8_t *data = malloc(*size);
    assert(fread(data, 1, *size, f) == *size);
    fclose(f);
    return data;
}

// How well two pieces of audio match, 1 being identical, trying small offsets.
static int best_shift;
static double match(const int16_t *a, const int16_t *b, int n, int reach) {
    double best = 0;
    for (int shift = -reach; shift <= reach; shift++) {
        double ab = 0, aa = 0, bb = 0;
        for (int i = 0; i < n; i++) {
            double x = a[i], y = b[i + shift];
            ab += x * y, aa += x * x, bb += y * y;
        }
        if (aa > 0 && bb > 0 && ab / sqrt(aa * bb) > best) best = ab / sqrt(aa * bb), best_shift = shift;
    }
    return best;
}

static void test_decoder(const char *mp3, const char *raw) {
    static decoder_t d;
    static int16_t out[DECODER_MAX_SAMPLES];
    uint32_t raw_size;
    const int16_t *reference = (const int16_t *)load(raw, &raw_size);
    file = load(mp3, &file_size);
    assert(decoder_open(&d, read_file, NULL, file_size));
    uint32_t expected_ms = (uint32_t)((uint64_t)raw_size / 2 * 1000 / SAMPLE_RATE);
    assert(abs((int)decoder_duration_ms(&d) - (int)expected_ms) < 150);

    int16_t *all = calloc(raw_size + 20000, 1);
    uint32_t total = 0;
    for (int n; (n = decoder_next(&d, out)) > 0; total += (uint32_t)n) memcpy(all + total, out, (size_t)n * 2);
    assert(total * 1000.0 / SAMPLE_RATE - expected_ms < 150);
    double whole = match(reference + 441000, all + 441000, 44100, 2500);
    printf("decoded %u samples, match with ffmpeg %.4f\n", total, whole);
    assert(whole > 0.999);

    for (uint32_t ms = 5000; ms < expected_ms - 3000; ms += 7000) {
        decoder_seek(&d, ms);
        int16_t piece[DECODER_MAX_SAMPLES * 12];
        int have = 0;
        for (int i = 0; i < 12; i++) have += decoder_next(&d, piece + have);
        uint32_t at = (uint32_t)((uint64_t)ms * SAMPLE_RATE / 1000);
        // Skip the first frames, which depend on data before the seek point.
        double energy = 0;
        for (int i = 0; i < 8 * 1152; i++) energy += (double)all[at + 4 * 1152 + i] * all[at + 4 * 1152 + i];
        double loudness = sqrt(energy / (8 * 1152));
        double m = match(piece + 4 * 1152, all + at + 4 * 1152, 8 * 1152, 12000);
        printf("seek to %u ms: match %.4f, loudness %.0f, %d ms late\n", ms, m, loudness,
               best_shift * 1000 / SAMPLE_RATE);
        assert(m > 0.99 && abs(best_shift) < SAMPLE_RATE / 5);
    }
    decoder_seek(&d, expected_ms + 5000);
    assert(decoder_next(&d, out) == 0);

    // Damaged and empty files must not crash or hang.
    srand(1);
    for (int round = 0; round < 50; round++) {
        for (int i = 0; i < 2000; i++) file[(uint32_t)rand() % file_size] = (uint8_t)rand();
        if (decoder_open(&d, read_file, NULL, file_size))
            while (decoder_next(&d, out) > 0) {}
    }
    memset(file, 0, file_size);
    assert(!decoder_open(&d, read_file, NULL, file_size));
    assert(!decoder_open(&d, read_file, NULL, 0));
}

static void test_known(void) {
    known_t k = {0};
    uint8_t dropped[6] = {0};
    uint8_t a[6] = {1}, b[6] = {2};
    assert(!known_use(&k, a, "A", dropped) && !known_use(&k, b, "B", dropped));
    assert(k.count == 2 && known_find(&k, b) == 0 && known_find(&k, a) == 1);
    assert(!known_use(&k, a, "", dropped)); // used again: to the front, name kept
    assert(k.count == 2 && known_find(&k, a) == 0 && strcmp(k.devices[0].name, "A") == 0);
    known_remove(&k, 0);
    assert(k.count == 1 && known_find(&k, a) == -1 && strcmp(k.devices[0].name, "B") == 0);
    known_remove(&k, 5);
    for (uint8_t i = 10; i < 10 + KNOWN_MAX - 1; i++) {
        uint8_t addr[6] = {i};
        assert(!known_use(&k, addr, "a name that is much longer than there is room for", dropped));
    }
    assert(k.count == KNOWN_MAX && !known_append(&k, a));
    assert(known_use(&k, a, NULL, dropped) && memcmp(dropped, b, 6) == 0 && k.count == KNOWN_MAX);
    assert(known_valid(&k, sizeof k) && !known_valid(&k, 4));
    k.count = 99;
    assert(!known_valid(&k, sizeof k));
}

// How long the light is lit in the next so many ms, looking every 20 ms as the player does
static uint32_t light_clock = 1000;
static uint32_t lit_ms(light_facts_t facts, light_t color, uint32_t ms) {
    uint32_t lit = 0;
    for (uint32_t i = 0; i < ms; i += 20, light_clock += 20) {
        light_t shown = light_now(facts, light_clock);
        assert(shown == LIGHT_OFF || shown == color);
        if (shown == color) lit += 20;
    }
    return lit;
}

static void test_light(void) {
    light_facts_t looking = {.looking = true}, idle = {0}, connected = {.connected = true};
    light_facts_t playing = {.connected = true, .playing = true}, watched = playing, no_card = {.card_trouble = true};
    watched.screen_on = true;
    assert(lit_ms(idle, LIGHT_OFF, 5000) == 5000);
    assert(lit_ms(looking, LIGHT_BLUE, 8000) == 2000);
    assert(lit_ms(idle, LIGHT_BLUE, 3000) > 500);   // blinks on between tries
    assert(lit_ms(looking, LIGHT_BLUE, 1000) == 0); // without starting the blink again
    assert(lit_ms(idle, LIGHT_BLUE, 4000) > 0 && lit_ms(idle, LIGHT_OFF, 4000) == 4000); // gave up
    assert(lit_ms(connected, LIGHT_BLUE, 10000) == 2000);
    assert(lit_ms(watched, LIGHT_OFF, 10000) == 10000);
    assert(lit_ms(playing, LIGHT_GREEN, 12000) == 180);
    assert(lit_ms(connected, LIGHT_OFF, 10000) == 10000);
    assert(lit_ms(no_card, LIGHT_ORANGE, 5000) == 5000);
    no_card.connected = true;
    assert(light_now(no_card, light_clock) == LIGHT_BLUE); // connecting shows even without a card
    light_clock += 2000;
    assert(lit_ms(no_card, LIGHT_ORANGE, 5000) == 5000);
}

// Plays a tone and returns the bars, looking every 40 ms as the screen does
static uint32_t bars_clock = 1000;
static bars_t bars_for(double hz, double size, bool playing, uint32_t ms) {
    static uint32_t at;
    bars_t bars = {0};
    for (uint32_t i = 0; i < ms; i += 40, bars_clock += 40) {
        int16_t sound[1764];
        for (int k = 0; k < 1764; k++, at++) sound[k] = (int16_t)(size * sin(2 * M_PI * hz * at / SAMPLE_RATE));
        spectrum_add(sound, 1764);
        spectrum_update(&bars, playing, bars_clock);
    }
    return bars;
}

static int highest(bars_t bars) {
    int best = 0;
    for (int b = 1; b < BARS; b++) if (bars.level[b] > bars.level[best]) best = b;
    return best;
}

static void test_spectrum(void) {
    assert(spectrum_set_delay(-5) == 0 && spectrum_set_delay(9999) < 372);
    assert(spectrum_set_delay(SPECTRUM_DELAY_MS) == SPECTRUM_DELAY_MS);
    bars_t none = {0}, bars = bars_for(0, 0, true, 1000);
    assert(memcmp(&bars, &none, sizeof bars) == 0); // silence
    static const double tones[][2] = {{108, 0}, {430, 5}, {1000, 8}, {3000, 12}, {7000, 15}}; // Hz, bar
    for (int i = 0; i < 5; i++) {
        bars = bars_for(tones[i][0], 8000, true, 3000);
        assert(highest(bars) == (int)tones[i][1] && bars.level[highest(bars)] == BAR_ROWS);
        assert(bars.level[(highest(bars) + 8) % BARS] == 0); // only near its pitch
    }
    bars = bars_for(1000, 1500, true, 3000);
    assert(bars.level[8] < BAR_ROWS);           // quieter than what came before
    bars = bars_for(1000, 1500, true, 20000);
    assert(bars.level[8] == BAR_ROWS);          // then adjusts to it
    bars = bars_for(1000, 1500, true, 160);
    bars = bars_for(0, 0, true, 160);
    assert(bars.level[8] >= BAR_ROWS - 1);      // the earbuds are still playing it
    bars = bars_for(1000, 1500, true, 1000);
    bars = bars_for(1000, 1500, false, 200);
    assert(bars.level[8] > 0 && bars.level[8] < BAR_ROWS && bars.peak[8] == BAR_ROWS); // falls, the peak hangs
    bars = bars_for(1000, 1500, false, 2000);
    assert(memcmp(&bars, &none, sizeof bars) == 0);
}

// Speech should use the whole height, and not sit at the top
static void test_spectrum_of_speech(const char *raw) {
    uint32_t size;
    const int16_t *sound = (const int16_t *)load(raw, &size);
    double sum[BARS] = {0};
    int most[BARS] = {0}, looks = 0;
    for (uint32_t at = 0; at + 1764 <= size / 2; at += 1764, looks++, bars_clock += 40) {
        bars_t bars;
        spectrum_add(sound + at, 1764);
        spectrum_update(&bars, true, bars_clock);
        for (int b = 0; b < BARS; b++) {
            sum[b] += bars.level[b];
            if (bars.level[b] > most[b]) most[b] = bars.level[b];
        }
    }
    printf("average bars, low to high:");
    for (int b = 0; b < BARS; b++) printf(" %.1f/%d", sum[b] / looks, most[b]);
    puts("");
    for (int b = 0; b < BARS; b++) assert(most[b] >= 6 && sum[b] / looks > 1 && sum[b] / looks < 8);
}

int main(int argc, char **argv) {
    assert(argc == 3);
    test_known();
    test_light();
    test_spectrum();
    test_spectrum_of_speech(argv[2]);
    test_decoder(argv[1], argv[2]);
    puts("ok");
}

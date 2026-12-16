// Runs on the Mac: checks the parts that do not need the hardware.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "decoder.h"
#include "known.h"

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

int main(int argc, char **argv) {
    assert(argc == 3);
    test_known();
    test_decoder(argv[1], argv[2]);
    puts("ok");
}

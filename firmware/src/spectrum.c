#include "spectrum.h"
#include <math.h>
#include <string.h>

#define PI 3.14159265f
#define RATE 22050     // half the sound's rate is plenty for speech
#define HISTORY 8192u  // 0.37 s; a power of two
#define SIZE 512       // samples looked at together, 23 ms; a power of two
#define ROW_DB 3.0f
#define FALL_DB 45.0f  // each second
#define PEAK_FALL_DB 30.0f
#define PEAK_HOLD_MS 500
#define TILT_DB 0.8f   // added for each bar, as high sounds in speech are weaker
#define QUIETEST_DB 95.0f // below this even the loudest bar does not reach the top
#define SETTLE_DB 1.0f // each second, how fast the bars adjust to a quieter recording

// Where each bar starts, in steps of 43 Hz: 100 Hz to 8 kHz, evenly spaced by ear
static const uint8_t edges[BARS + 1] = {2, 3, 4, 5, 7, 9, 12, 16, 21, 27, 36, 47, 62, 82, 108, 141, 186};

static int16_t history[HISTORY];
static uint32_t added;
static uint32_t delay = SPECTRUM_DELAY_MS * RATE / 1000;

void spectrum_add(const int16_t *sound, int samples) {
    for (int i = 0; i + 1 < samples; i += 2) history[added++ % HISTORY] = (int16_t)((sound[i] + sound[i + 1]) / 2);
}

int spectrum_set_delay(int ms) {
    int most = (int)(HISTORY - SIZE) * 1000 / RATE;
    ms = ms < 0 ? 0 : ms > most ? most : ms;
    delay = (uint32_t)(ms * RATE / 1000);
    return ms;
}

// A plain fast Fourier transform, in place
static void transform(float *re, float *im) {
    static float cosine[SIZE / 2], sine[SIZE / 2];
    if (cosine[0] == 0)
        for (int i = 0; i < SIZE / 2; i++) cosine[i] = cosf(2 * PI * (float)i / SIZE), sine[i] = -sinf(2 * PI * (float)i / SIZE);
    for (int i = 1, j = 0; i < SIZE; i++) {
        int bit = SIZE / 2;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float swap = re[i];
            re[i] = re[j], re[j] = swap; // im is all zero so far
        }
    }
    for (int half = 1; half < SIZE; half *= 2)
        for (int start = 0; start < SIZE; start += 2 * half)
            for (int k = 0; k < half; k++) {
                int a = start + k, b = a + half, turn = k * (SIZE / 2 / half);
                float r = re[b] * cosine[turn] - im[b] * sine[turn], i = re[b] * sine[turn] + im[b] * cosine[turn];
                re[b] = re[a] - r, im[b] = im[a] - i;
                re[a] += r, im[a] += i;
            }
}

static void measure(float loud[BARS]) {
    static float window[SIZE], re[SIZE], im[SIZE];
    if (window[SIZE / 2] == 0)
        for (int i = 0; i < SIZE; i++) window[i] = 0.5f - 0.5f * cosf(2 * PI * (float)i / SIZE);
    uint32_t from = added - delay - SIZE;
    for (uint32_t i = 0; i < SIZE; i++) re[i] = window[i] * history[(from + i) % HISTORY];
    memset(im, 0, sizeof im);
    transform(re, im);
    for (int b = 0; b < BARS; b++) {
        float power = 1;
        for (int i = edges[b]; i < edges[b + 1]; i++) power += re[i] * re[i] + im[i] * im[i];
        loud[b] = 10 * log10f(power) + TILT_DB * (float)b;
    }
}

static uint8_t rows(float db, float top) {
    float lit = BAR_ROWS - (top - db) / ROW_DB;
    return lit <= 0 ? 0 : lit >= BAR_ROWS ? BAR_ROWS : (uint8_t)(lit + 0.5f);
}

void spectrum_update(bars_t *bars, bool playing, uint32_t now) {
    static float level[BARS], peak[BARS], top = QUIETEST_DB;
    static uint32_t peak_at[BARS], last;
    float loud[BARS] = {0}, seconds = (float)(now - last) / 1000;
    last = now;
    if (playing) {
        measure(loud);
        top -= SETTLE_DB * (seconds < 1 ? seconds : 1);
        if (top < QUIETEST_DB) top = QUIETEST_DB;
        for (int b = 0; b < BARS; b++) if (loud[b] > top) top = loud[b];
    }
    for (int b = 0; b < BARS; b++) { // up at once, down smoothly
        level[b] = fmaxf(loud[b], level[b] - FALL_DB * seconds);
        if (level[b] >= peak[b]) peak[b] = level[b], peak_at[b] = now;
        else if (now - peak_at[b] > PEAK_HOLD_MS) peak[b] = fmaxf(level[b], peak[b] - PEAK_FALL_DB * seconds);
        bars->level[b] = rows(level[b], top);
        bars->peak[b] = rows(peak[b], top);
    }
}

// The bars that dance to the sound: how loud it is from low to high pitch.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define BARS 16
#define BAR_ROWS 10

typedef struct {
    uint8_t level[BARS]; // rows lit from the bottom, 0 to BAR_ROWS
    uint8_t peak[BARS];  // the row that hangs above for a moment, or 0
} bars_t;

void spectrum_add(const int16_t *sound, int samples); // 44.1 kHz, an even number, as it is sent
void spectrum_update(bars_t *bars, bool playing, uint32_t now_ms); // about 25 times a second
// The earbuds play sound a little after it is sent, so the bars wait too. Returns what was set.
#define SPECTRUM_DELAY_MS 200
int spectrum_set_delay(int ms);

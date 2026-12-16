// Decodes audio on the second core into a buffer that Bluetooth reads from.
#pragma once
#include "decoder.h"

bool player_init(read_fn read, void *context, uint32_t size); // false if it cannot be played
int player_read(int16_t *out, int samples); // fills out with sound or silence; returns real samples
void player_seek(uint32_t ms);
bool player_ended(void);
uint32_t player_position_ms(void);
uint32_t player_duration_ms(void);

typedef struct {
    uint32_t gaps;          // times the buffer ran dry
    uint32_t frames;        // decoded so far
    uint32_t average_us;    // to decode one 26 ms frame
    uint32_t longest_us;
    uint32_t stack_free;    // bytes never used on the second core
} player_stats_t;
player_stats_t player_stats(void);

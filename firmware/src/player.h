// Decodes audio on the second core into a buffer that Bluetooth reads from. That core
// also does everything that uses the card, so the main one never waits for it.
#pragma once
#include "decoder.h"

typedef struct {
    read_fn read;
    void *context;
    uint32_t size; // 0 if it could not be opened
} source_t;

void player_start(void);

// The second core takes one task at a time: opening something to play, or a job.
// These return false, doing nothing, while it has one.
bool player_open(source_t (*open)(int which), int which, uint32_t start_ms);
bool player_job(int (*job)(void));
bool player_busy(void);
int player_job_result(void); // once not busy

int player_read(int16_t *out, int samples); // fills out with sound or silence; returns real samples
// The memory for decoded sound, for something else to use while nothing is loaded
uint8_t *player_spare_space(void); // 32 KB
void player_seek(uint32_t ms);
bool player_ended(void);
bool player_failed(void); // what was opened is unplayable or stopped being readable
uint32_t player_position_ms(void);
uint32_t player_duration_ms(void); // 0 while opening

typedef struct {
    uint32_t gaps;          // times the buffer ran dry
    uint32_t frames;        // decoded so far
    uint32_t average_us;    // to read and decode one 26 ms frame
    uint32_t longest_us;
    uint32_t longest_job_us;
    uint32_t stack_free;    // bytes never used on the second core
} player_stats_t;
player_stats_t player_stats(void);

// The logo: a floppy disk with a cassette for a label. Made by tools/make_logo.py.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define LOGO_SIZE 200
#define LOGO_RUNS 7326
#define LOGO_REEL 32
#define LOGO_FRAMES 12 // in a quarter turn, which looks like a whole one
#define LOGO_REEL_X 52
#define LOGO_REEL_Y 98
#define LOGO_REEL_STEP 64
#define LOGO_FRAME_MS 40
extern const uint16_t logo_colors[];
extern const uint8_t logo_runs[LOGO_RUNS * 2]; // a length and a color, row after row
extern const uint8_t logo_reels[LOGO_FRAMES][LOGO_REEL * LOGO_REEL];

// Fills the screen with the logo in motion, as it is after so many ms. Entering means it
// starts from an empty screen. Again means the last picture was this one too, which saves work.
void logo_draw(uint32_t ms, bool entering, bool again);

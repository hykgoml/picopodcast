// Draws into a picture of the screen held in memory.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "fonts.h"

#define SCREEN_W 320
#define SCREEN_H 240
extern uint16_t gfx_screen[SCREEN_W * SCREEN_H]; // RGB565

#define RGB(hex) ((uint16_t)(((hex) >> 8 & 0xF800) | ((hex) >> 5 & 0x07E0) | ((hex) >> 3 & 0x001F)))

typedef enum { LEFT, CENTER, RIGHT } align_t;

void gfx_clear(uint16_t color);
void gfx_rect(int x0, int y0, int x1, int y1, uint16_t color); // both corners included

// Converts UTF-8 to capital letters the font has, as glyph numbers. Returns how many.
#define TEXT_MAX 160
int gfx_prepare(const char *text, uint8_t glyphs[TEXT_MAX]);
void gfx_glyphs(int x, int y, const uint8_t *glyphs, int count, uint16_t color);
// Draws text cut to fit in room pixels, with an ellipsis. Returns its width.
int gfx_text(int x, int y, const char *text, uint16_t color, align_t align, int room);

// Glowing digits centered on (x, y). Text may hold digits and colons.
int gfx_digits_width(const digit_font_t *font, const char *text);
void gfx_digits(int x, int y, const char *text, const digit_font_t *font, uint16_t color, uint16_t unlit, align_t align);

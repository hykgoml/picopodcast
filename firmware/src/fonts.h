// Pictures of characters, made by tools/make_fonts.py.
#pragma once
#include <stdint.h>

// VCR OSD Mono: ASCII, then U+00A0 to U+00FF, then the five characters below
#define TEXT_W 12
#define TEXT_H 25
#define TEXT_GLYPHS (95 + 96 + 5)
#define TEXT_EXTRA {0x2018, 0x2019, 0x201C, 0x201D, 0x2026}
#define GLYPH_ELLIPSIS (TEXT_GLYPHS - 1)
extern const uint16_t text_glyphs[TEXT_GLYPHS][TEXT_H]; // bit 0 is the left
extern const char plain_letters[129];                   // for U+0100 to U+017F

// VFDigit 7B: glowing seven-segment digits
typedef struct {
    int size, advance, width, height, pad, digit_height;
    const uint8_t *pixels; // 0 to 255; first all segments, then 0 to 9
} digit_font_t;
extern const digit_font_t digit_font_104, digit_font_84, digit_font_52, digit_font_34;

#include "gfx.h"

uint16_t gfx_screen[SCREEN_W * SCREEN_H];

void gfx_rect(int x0, int y0, int x1, int y1, uint16_t color) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
    if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) gfx_screen[y * SCREEN_W + x] = color;
}

void gfx_clear(uint16_t color) { gfx_rect(0, 0, SCREEN_W - 1, SCREEN_H - 1, color); }

// Reads one character; invalid bytes become '?'.
static uint32_t next_char(const uint8_t **at) {
    const uint8_t *p = *at;
    uint32_t c = *p++;
    int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (more < 0) c = '?';
    if (more > 0) c &= 0x3Fu >> more;
    for (; more > 0; more--) {
        if ((*p & 0xC0) != 0x80) {
            c = '?';
            break;
        }
        c = c << 6 | (*p++ & 0x3F);
    }
    *at = p;
    return c;
}

// Returns -1 for characters to leave out.
static int glyph_for(uint32_t c) {
    static const uint16_t extra[] = TEXT_EXTRA;
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) c -= 32;
    if (c == 0xFF) c = 'Y';
    if (c >= 0x100 && c < 0x180) c = (uint8_t)plain_letters[c - 0x100];
    if (c >= 0x2010 && c <= 0x2015) c = '-';
    if (c == '\t' || c == 0xA0 || c == 0x202F || c == 0x2009) c = ' ';
    if (c >= 0x20 && c < 0x7F) return (int)c - 0x20;
    if (c > 0xA0 && c < 0x100 && c != 0xAD) return 95 + (int)c - 0xA0;
    for (int i = 0; i < 5; i++)
        if (extra[i] == c) return 95 + 96 + i;
    if (c < 0x20 || c == 0xAD || (c >= 0x300 && c < 0x370) || (c >= 0x200B && c <= 0x200F) ||
        (c >= 0xFE00 && c <= 0xFE0F) || c >= 0x1F000) return -1; // accents on their own, emoji
    return '?' - 0x20;
}

int gfx_prepare(const char *text, uint8_t glyphs[TEXT_MAX]) {
    const uint8_t *at = (const uint8_t *)text;
    int count = 0;
    while (*at && count < TEXT_MAX) {
        int glyph = glyph_for(next_char(&at));
        if (glyph < 0 || (glyph == 0 && (count == 0 || glyphs[count - 1] == 0))) continue; // extra spaces
        glyphs[count++] = (uint8_t)glyph;
    }
    while (count > 0 && glyphs[count - 1] == 0) count--;
    return count;
}

void gfx_glyphs(int x, int y, const uint8_t *glyphs, int count, uint16_t color) {
    for (int i = 0; i < count; i++, x += TEXT_W)
        for (int row = 0; row < TEXT_H; row++) {
            if (y + row < 0 || y + row >= SCREEN_H) continue;
            uint32_t bits = text_glyphs[glyphs[i]][row];
            for (int column = 0; bits; column++, bits >>= 1)
                if ((bits & 1) && x + column >= 0 && x + column < SCREEN_W)
                    gfx_screen[(y + row) * SCREEN_W + x + column] = color;
        }
}

int gfx_text(int x, int y, const char *text, uint16_t color, align_t align, int room) {
    uint8_t glyphs[TEXT_MAX];
    int count = gfx_prepare(text, glyphs), fits = room / TEXT_W;
    if (fits < 1) return 0;
    if (count > fits) {
        count = fits - 1;
        while (count > 0 && glyphs[count - 1] == 0) count--;
        glyphs[count++] = GLYPH_ELLIPSIS;
    }
    int width = count * TEXT_W;
    gfx_glyphs(align == LEFT ? x : align == RIGHT ? x - width : x - width / 2, y, glyphs, count, color);
    return width;
}

static uint16_t mix(uint16_t under, uint16_t over, uint32_t alpha) {
    uint32_t a = (alpha + 4) >> 3; // 0 to 32
    uint32_t u = (under | (uint32_t)under << 16) & 0x07E0F81F, o = (over | (uint32_t)over << 16) & 0x07E0F81F;
    uint32_t m = ((u * (32 - a) + o * a + 0x02008010) >> 5) & 0x07E0F81F;
    return (uint16_t)(m | m >> 16);
}

static void picture(int x, int y, const digit_font_t *font, int index, uint16_t color) {
    const uint8_t *alpha = font->pixels + index * font->width * font->height;
    for (int row = 0; row < font->height; row++, alpha += font->width) {
        if (y + row < 0 || y + row >= SCREEN_H) continue;
        for (int column = 0; column < font->width; column++) {
            if (!alpha[column] || x + column < 0 || x + column >= SCREEN_W) continue;
            uint16_t *pixel = &gfx_screen[(y + row) * SCREEN_W + x + column];
            *pixel = mix(*pixel, color, alpha[column]);
        }
    }
}

static int colon_width(const digit_font_t *font) { return (font->size * 26 + 50) / 100; }

int gfx_digits_width(const digit_font_t *font, const char *text) {
    int width = 0;
    for (; *text; text++) width += *text == ':' ? colon_width(font) : font->advance;
    return width;
}

static void dot(int cx2, int cy2, int radius, uint16_t color) { // the center is in half pixels
    for (int y = cy2 / 2 - radius - 1; y <= cy2 / 2 + radius + 1; y++)
        for (int x = cx2 / 2 - radius - 1; x <= cx2 / 2 + radius + 1; x++) {
            int dx = 2 * x - cx2, dy = 2 * y - cy2;
            if (dx * dx + dy * dy <= 4 * radius * radius + 2 * radius) gfx_rect(x, y, x, y, color);
        }
}

void gfx_digits(int x, int y, const char *text, const digit_font_t *font, uint16_t color, uint16_t unlit, align_t align) {
    int width = gfx_digits_width(font, text);
    if (align == CENTER) x -= width / 2;
    if (align == RIGHT) x -= width;
    for (int pass = 0; pass < 2; pass++) { // unlit segments go under every glow
        int at = x;
        for (const char *c = text; *c; c++) {
            if (*c == ':') {
                int w = colon_width(font), up = font->digit_height * 18 / 100, lean = font->size / 50;
                if (pass) {
                    dot(2 * at + w + 2 * lean, 2 * (y - up) - 1, font->size / 22, color);
                    dot(2 * at + w - 2 * lean, 2 * (y + up) - 1, font->size / 22, color);
                }
                at += w;
            } else {
                picture(at - font->pad, y - font->height / 2 - 1, font, pass ? 1 + *c - '0' : 0, pass ? color : unlit);
                at += font->advance;
            }
        }
    }
}

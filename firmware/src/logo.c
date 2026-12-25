#include "logo.h"
#include "gfx.h"

#define SLIDE_MS 700    // the disk comes in from the right
#define STRIPE_LAG 90   // each stripe sets off this much later than the one above
#define STRIPE_H 12
#define STRIPE_STEP 15
#define GLINT 36        // half the width of the light that runs along the stripes
#define GLINT_EVERY 1400 // ms

// Racing stripes, leaning like the logo's, with a light running along them. Beside means
// only where the disk does not cover them.
static void draw_stripes(uint32_t ms, bool entering, bool beside) {
    static const uint32_t colors[] = {0xffd23f, 0xff9a1f, 0xf2542d, 0xc2316b};
    const int top = (SCREEN_H - 4 * STRIPE_STEP) / 2;
    for (int s = 0; s < 4; s++) {
        int32_t since = (int32_t)ms - s * STRIPE_LAG;
        if (since < 0 && entering) continue;
        int head = entering && since < 400 ? since * (SCREEN_W + 60) / 400 : SCREEN_W + 60;
        int light = (int)((ms + GLINT_EVERY - (uint32_t)(s * 60)) % GLINT_EVERY) * (SCREEN_W + 200) / GLINT_EVERY - 100;
        uint16_t shades[GLINT + 1]; // from the middle of the light outward
        for (int d = 0; d <= GLINT; d++) {
            uint32_t mixed = 0;
            for (int shift = 0; shift < 24; shift += 8) {
                uint32_t c = colors[s] >> shift & 255;
                mixed |= (c + (255 - c) * (uint32_t)(GLINT - d) / GLINT) << shift;
            }
            shades[d] = RGB(mixed);
        }
        for (int row = 0; row < STRIPE_H; row++) {
            int y = top + s * STRIPE_STEP + row, lean = (s * STRIPE_STEP + row) * 58 / 100;
            uint16_t *line = &gfx_screen[y * SCREEN_W];
            for (int x = 0; x < SCREEN_W && x < head - lean; x++) {
                if (beside && x == (SCREEN_W - LOGO_SIZE) / 2) x += LOGO_SIZE;
                int d = x + lean - light;
                if (d < 0) d = -d;
                line[x] = shades[d < GLINT ? d : GLINT];
            }
        }
    }
}

static void draw_disk(int left, int top, uint8_t background) {
    int x = 0, y = top;
    for (int run = 0; run < LOGO_RUNS; run++) {
        uint8_t color = logo_runs[run * 2 + 1];
        for (int length = logo_runs[run * 2]; length > 0;) { // a run can go on in the next row
            int count = length < LOGO_SIZE - x ? length : LOGO_SIZE - x;
            if (color != background && left + x < SCREEN_W) gfx_rect(left + x, y, left + x + count - 1, y, logo_colors[color]);
            length -= count;
            x += count;
            if (x == LOGO_SIZE) x = 0, y++;
        }
    }
}

void logo_draw(uint32_t ms, bool entering, bool again) {
    static bool settled; // the disk was in place in the last picture
    const uint8_t background = logo_runs[1]; // left clear, so that the stripes show
    const int top = (SCREEN_H - LOGO_SIZE) / 2;
    int left = (SCREEN_W - LOGO_SIZE) / 2;
    if (entering && ms < SLIDE_MS) { // slowing down as it arrives
        int rest = (int)(SLIDE_MS - ms);
        left += rest * rest / SLIDE_MS * SCREEN_W / SLIDE_MS;
    }
    if (again && settled) {
        draw_stripes(ms, entering, true);
    } else {
        gfx_clear(logo_colors[background]);
        draw_stripes(ms, entering, false);
        draw_disk(left, top, background);
        settled = !entering || ms >= SLIDE_MS;
    }
    const uint8_t *reel = logo_reels[ms / LOGO_FRAME_MS % LOGO_FRAMES];
    for (int which = 0; which < 2; which++)
        for (int i = 0; i < LOGO_REEL * LOGO_REEL; i++) {
            int dx = i % LOGO_REEL * 2 + 1 - LOGO_REEL, dy = i / LOGO_REEL * 2 + 1 - LOGO_REEL;
            if (dx * dx + dy * dy > 29 * 29) continue; // the tape beside the reel
            int at = left + LOGO_REEL_X + which * LOGO_REEL_STEP + i % LOGO_REEL;
            if (at < SCREEN_W) gfx_screen[(top + LOGO_REEL_Y + i / LOGO_REEL) * SCREEN_W + at] = logo_colors[reel[i]];
        }
}

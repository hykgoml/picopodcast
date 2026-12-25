# /// script
# dependencies = ["pillow", "resvg-py"]
# ///
"""Turns assets/logo.svg into src/logo_data.c, in a small palette.

The whole logo is stored as runs of pixels. The turning reel is stored as small pictures
that go over both reels. It has four teeth, so a quarter turn is enough.
"""

import io
from pathlib import Path

import resvg_py
from PIL import Image

SIZE, COLORS = 200, 64
REEL, FRAMES = 32, 12
REEL_X, REEL_Y, REEL_STEP = 52, 98, 64  # the left reel, and how far right the other one is
TEETH = '<g id="teeth">'
BACKGROUND = (0x04, 0x0A, 0x0B)  # DARK in ui.c
ROOT = Path(__file__).parent.parent

svg = (ROOT / "assets/logo.svg").read_text()
assert TEETH in svg


def render(angle):
    turned = svg.replace(TEETH, f'<g id="teeth" transform="rotate({angle} 47 80)">')
    data = resvg_py.svg_to_bytes(svg_string=turned, width=SIZE * 4, height=SIZE * 4)
    big = Image.open(io.BytesIO(bytes(data))).convert("RGBA")
    flat = Image.new("RGBA", big.size, (*BACKGROUND, 255))
    flat.alpha_composite(big)
    return flat.convert("RGB").resize((SIZE, SIZE), Image.LANCZOS)


# One picture for everything, so that it shares a palette
sheet = Image.new("RGB", (SIZE, SIZE + REEL * FRAMES), BACKGROUND)
sheet.paste(render(0), (0, 0))
for n in range(FRAMES):
    reel = render(90 * n / FRAMES).crop((REEL_X, REEL_Y, REEL_X + REEL, REEL_Y + REEL))
    sheet.paste(reel, (0, SIZE + REEL * n))
image = sheet.quantize(COLORS, dither=Image.Dither.NONE)
reels = image.crop((0, SIZE, REEL, SIZE + REEL * FRAMES)).tobytes()
pixels, palette = image.crop((0, 0, SIZE, SIZE)).tobytes(), image.getpalette()
corner = pixels[0]
colors = [tuple(palette[i * 3:i * 3 + 3]) for i in range(max(pixels + reels) + 1)]
colors[corner] = BACKGROUND  # so that the edge of the picture does not show

runs, at = [], 0
while at < len(pixels):
    end = at
    while end < len(pixels) and pixels[end] == pixels[at] and end - at < 255:
        end += 1
    runs += [end - at, pixels[at]]
    at = end


def lines(values, form, per_line):
    return "".join("    " + ", ".join(form(v) for v in values[i:i + per_line]) + ",\n"
                   for i in range(0, len(values), per_line))


(ROOT / "src/logo_data.c").write_text(
    '// Made by tools/make_logo.py from assets/logo.svg.\n#include "logo.h"\n\n'
    "const uint16_t logo_colors[] = {\n"
    + lines([(r >> 3) << 11 | (g >> 2) << 5 | b >> 3 for r, g, b in colors], "0x{:04x}".format, 12) + "};\n\n"
    f"const uint8_t logo_runs[LOGO_RUNS * 2] = {{\n" + lines(runs, str, 24) + "};\n\n"
    "const uint8_t logo_reels[LOGO_FRAMES][LOGO_REEL * LOGO_REEL] = {\n"
    + "".join("  {\n" + lines(reels[i:i + REEL * REEL], str, REEL) + "  },\n" for i in range(0, len(reels), REEL * REEL))
    + "};\n")
(ROOT / "src/logo.h").write_text(
    "// The logo: a floppy disk with a cassette for a label. Made by tools/make_logo.py.\n#pragma once\n"
    "#include <stdbool.h>\n#include <stdint.h>\n\n"
    f"#define LOGO_SIZE {SIZE}\n#define LOGO_RUNS {len(runs) // 2}\n"
    f"#define LOGO_REEL {REEL}\n#define LOGO_FRAMES {FRAMES} // in a quarter turn, which looks like a whole one\n"
    f"#define LOGO_REEL_X {REEL_X}\n#define LOGO_REEL_Y {REEL_Y}\n#define LOGO_REEL_STEP {REEL_STEP}\n#define LOGO_FRAME_MS 40\n"
    "extern const uint16_t logo_colors[];\n"
    "extern const uint8_t logo_runs[LOGO_RUNS * 2]; // a length and a color, row after row\n"
    "extern const uint8_t logo_reels[LOGO_FRAMES][LOGO_REEL * LOGO_REEL];\n\n"
    "// Fills the screen with the logo in motion, as it is after so many ms. Entering means it\n// starts from an empty screen. Again means the last picture was this one too, which saves work.\nvoid logo_draw(uint32_t ms, bool entering, bool again);\n")
print(f"{len(colors)} colors, {len(runs) + len(reels)} bytes")

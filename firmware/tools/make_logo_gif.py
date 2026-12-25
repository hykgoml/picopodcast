# /// script
# dependencies = ["pillow"]
# ///
"""Makes assets/logo.gif, the moving logo as the player draws it. Run with: uv run tools/make_logo_gif.py"""

import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).parent.parent
sys.path.insert(0, str(ROOT / "simulator"))
from screens import Player  # noqa: E402

FRAME_MS, FRAMES = 40, 36  # three turns of the reels and one pass of the light, so it loops
REEL_FRAMES, LIGHT_MS = 12, 1400

player = Player()
images = []
for i in range(FRAMES):
    light = i * LIGHT_MS // FRAMES
    # A moment when both the light and the reels are where they should be
    ms = next(m for m in range(light, light + LIGHT_MS * REEL_FRAMES, LIGHT_MS)
              if m // FRAME_MS % REEL_FRAMES == i % REEL_FRAMES)
    player.lib.logo_draw(ms, False, False)
    images.append(player.image().resize((640, 480), Image.NEAREST))

sheet = Image.new("RGB", (640, 480 * FRAMES))
for i, image in enumerate(images):
    sheet.paste(image, (0, 480 * i))
palette = sheet.quantize(256, dither=Image.Dither.NONE)
frames = [image.quantize(palette=palette, dither=Image.Dither.NONE) for image in images]
frames[0].save(ROOT / "assets/logo.gif", save_all=True, append_images=frames[1:], duration=FRAME_MS, loop=0, optimize=False)

# /// script
# dependencies = ["pillow", "fonttools"]
# ///
"""Turns the two fonts into C arrays. Run with: uv run tools/make_fonts.py"""

import unicodedata
from pathlib import Path

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).parent.parent
VCR = ROOT / "third_party/fonts/VCR_OSD_MONO.ttf"
SEGMENTS = ROOT / "third_party/fonts/VFDigit7B.otf"
CELL_W, CELL_H, EXTRA = 12, 25, "‘’“”…"
PAD = 14  # room for the glow around a digit


def text_font() -> list[str]:
    font = ImageFont.truetype(str(VCR), 21)
    have = TTFont(VCR).getBestCmap()
    assert font.getlength("A" * 10) == CELL_W * 10
    out = ["const uint16_t text_glyphs[TEXT_GLYPHS][TEXT_H] = {"]
    for char in [chr(c) for c in range(0x20, 0x7F)] + [chr(c) for c in range(0xA0, 0x100)] + list(EXTRA):
        image = Image.new("1", (16, CELL_H))
        draw = ImageDraw.Draw(image)
        draw.fontmode = "1"
        shown = char if ord(char) in have else "?"
        draw.text((0, 0), shown, font=font, fill=1)
        assert draw.textbbox((0, 0), shown, font=font)[3] <= CELL_H, char
        rows = [sum(1 << x for x in range(16) if image.getpixel((x, y))) for y in range(CELL_H)]
        out.append("    {" + ",".join(map(str, rows)) + "},")
    out.append("};")
    # Plain letters to use for U+0100 to U+017F, which the font lacks
    special = {"Đ": "D", "Ħ": "H", "ı": "I", "Ł": "L", "Œ": "O", "Ŧ": "T", "ĸ": "K", "Ŋ": "N", "Ĳ": "I", "ŉ": "N", "Ŀ": "L"}
    plain = ""
    for code in range(0x100, 0x180):
        char = chr(code)
        char = special.get(char) or special.get(char.upper()) or unicodedata.normalize("NFD", char)[0].upper()
        plain += char if char.isascii() and char.isalpha() else "?"
    out.append(f'const char plain_letters[129] = "{plain}";')
    return out


def digits(size: int, pad: int = PAD, blur: float = 5) -> list[str]:
    font = ImageFont.truetype(str(SEGMENTS), size)
    advance = round(size * 0.6)
    left, top, right, bottom = font.getbbox("8")
    width, height = advance + 2 * pad, int(bottom - top) + 2 * pad
    offset = -(top + bottom) / 2 + height / 2

    def lit(char: str) -> Image.Image:
        image = Image.new("L", (width, height))
        ImageDraw.Draw(image).text((pad, offset), char, font=font, fill=255)
        return image

    def array(image: Image.Image) -> str:
        return "{" + ",".join(map(str, image.tobytes())) + "},"
    out = [f"static const uint8_t digits_{size}[11][{width * height}] = {{", array(lit("8"))]
    for char in "0123456789":
        sharp = lit(char)
        glow = sharp.filter(ImageFilter.GaussianBlur(blur)).point(lambda v: int(v * 0.42))
        pairs = zip(sharp.tobytes(), glow.tobytes(), strict=True)
        both = Image.frombytes("L", sharp.size, bytes(255 - (255 - a) * (255 - b) // 255 for a, b in pairs))
        out.append(array(both))
    out.append("};")
    out.append(f"const digit_font_t digit_font_{size} = {{{size}, {advance}, {width}, {height}, {pad}, "
               f"{int(bottom - top)}, digits_{size}[0]}};")
    return out


lines = ["// Made by tools/make_fonts.py. See third_party/fonts/LICENSES.txt.", '#include "fonts.h"', ""]
(ROOT / "src/font_data.c").write_text("\n".join(lines + text_font() + digits(104) + digits(84) + digits(52, 8, 2.5)
                                           + digits(34, 6, 1.7)) + "\n")

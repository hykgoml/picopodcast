"""Compiles the player's screens for the Mac and lets Python press the buttons."""

import ctypes
import subprocess
import tempfile
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).parent.parent
W, H = 320, 240
STEP = 20


class Player:
    def __init__(self):
        out = Path(tempfile.mkdtemp()) / "screens.dylib"
        sources = [ROOT / "src" / f for f in ("ui.c", "gfx.c", "font_data.c", "logo.c", "logo_data.c")] + [ROOT / "simulator/fake_player.c"]
        subprocess.run(["cc", "-std=c11", "-O1", "-Wall", "-Wextra", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        "-dynamiclib", f"-I{ROOT / 'src'}", *map(str, sources), "-o", str(out)], check=True)
        self.lib = ctypes.CDLL(str(out))
        self.lib.ui_awake.restype = self.lib.ui_update.restype = ctypes.c_bool
        self.lib.ui_key.argtypes = [ctypes.c_int, ctypes.c_bool, ctypes.c_uint32]
        self.pixels = (ctypes.c_uint16 * (W * H)).in_dll(self.lib, "gfx_screen")
        self.now = 1000
        self.draws = 0
        self.lib.fake_start(self.now)
        self.wait(STEP)

    def number(self, name: str) -> int:
        return ctypes.c_int.in_dll(self.lib, name).value

    def wait(self, ms: int) -> None:
        for _ in range(0, ms, STEP):
            self.now += STEP
            self.lib.fake_pass(STEP)
            self.draws += self.lib.ui_update(self.now)

    def idle(self, ms: int) -> None:
        """Like wait, but quicker for long times: the screen is only looked at once a second."""
        for _ in range(0, ms, 1000):
            self.now += 1000
            self.lib.fake_pass(1000)
            self.draws += self.lib.ui_update(self.now)

    def key(self, key: str, down: bool) -> None:
        self.lib.ui_key("ABXY+-".index(key), down, self.now)

    def press(self, keys: str, hold: int = 60) -> None:
        for key in keys:
            self.key(key, True)
            self.wait(hold)
            self.key(key, False)
            self.wait(40)

    @property
    def volume(self) -> int:
        return self.lib.fake_volume()

    @property
    def awake(self) -> bool:
        return self.lib.ui_awake()

    def image(self) -> Image.Image:
        data = bytearray()
        for p in self.pixels:
            r, g, b = p >> 11, p >> 5 & 63, p & 31
            data += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
        return Image.frombytes("RGB", (W, H), bytes(data))

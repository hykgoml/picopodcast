# Player firmware

For the Raspberry Pi Pico 2 W with a Pimoroni Pico Display Pack 2.0. It pairs with
Bluetooth headphones and plays a spoken test clip, using the screen and buttons or by
typing over USB. Reading the card comes later, so settings are not kept yet.

The display driver has not been tried on a real display yet.

Needs CMake, Ninja, the Arm GNU toolchain, picotool, ffmpeg, and Pico SDK 2.3.1 with
its submodules.

```
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
ninja -C build
picotool load -f -x build/player.uf2
```

To control it, run `screen /dev/cu.usbmodem*` and type `help`. Leave with Ctrl-A, K, Y.

## Volume buttons

Two push buttons, each between its pin and ground. They need no resistors, and the player
works without them.

| Button | Pin |
|---|---|
| Louder | GP4 (physical pin 6) |
| Quieter | GP5 (physical pin 7) |
| Ground for both | GND (physical pin 8) |

## On the Mac

- `uv run simulator/__main__.py` opens the player's screens in a window, with made-up podcasts.
- `uv run tests/test_screens.py` presses the buttons and compares each screen with its
  approved design in `tests/screens`.
- `tests/run.sh` tests the MP3 decoder and the paired list.
- `uv run tools/make_fonts.py` rebuilds `src/font_data.c` from the fonts.

| File | Job |
|---|---|
| `main.c` | Startup, the main loop, typed commands |
| `app.c` | Play, pause and volume; connects the parts below |
| `ui.c` | Screens, buttons and settings |
| `gfx.c` | Drawing text, digits and boxes |
| `display.c` | The display, backlight and buttons |
| `headphones.c` | Finding, pairing, reconnecting, sending sound |
| `player.c` | Keeps a buffer of decoded sound filled, on the second core |
| `decoder.c` | MP3 decoding and skipping, using minimp3 |
| `known.c` | The list of paired headphones |

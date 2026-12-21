# Player firmware

For the Raspberry Pi Pico 2 W with a Pimoroni Pico Display Pack 2.0. It pairs with
Bluetooth headphones and plays the podcasts the Mac app put on its card, using the screen
and buttons or by typing over USB.

The display and reading the card work on real hardware; saving to the card has not been tried
there yet. To put podcasts on the card, use a card reader on the Mac; the player does not appear as a USB
drive yet.

## The card

- Your place is saved when you pause, 2 seconds after a skip, and every 30 seconds while playing.
  Losing power at any moment leaves either the old or the new place, never a broken file.
- Autoplay plays the next unfinished episode down the same show's list, then stops.
- Settings and volume are kept on the card. A setting changed later in the Mac app wins.
- It reads FAT32 cards and shows up to 1,000 episodes from 200 shows.

| Reader | Pico |
|---|---|
| CS | GP9 (physical pin 12) |
| SCK | GP10 (physical pin 14) |
| MOSI | GP11 (physical pin 15) |
| MISO | GP28 (physical pin 34) |
| 3V3 | 3V3(OUT) (physical pin 36) |
| GND | GND (physical pin 38) |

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
| Louder | GP1 (physical pin 2) |
| Quieter | GP4 (physical pin 6) |
| Ground for both | GND (physical pin 3 or 8) |

## Status light

The colored light beside the screen. Settings turns it off, low or high, and typing `light`
shows each color.

| Light | Meaning |
|---|---|
| Blue, blinking slowly | Looking for the earbuds |
| Blue for 2 seconds | Earbuds connected |
| Orange | The card is missing or cannot be read |
| Green, a short blink every 4 seconds | Playing with the screen off |

## On the Mac

- `uv run simulator/__main__.py` opens the player's screens in a window, with made-up podcasts.
- `uv run tests/test_screens.py` presses the buttons and compares each screen with its
  approved design in `tests/screens`.
- `uv run --project ../mac python tests/test_card.py` fills pretend cards with the Mac app's code
  and uses them with the player's, including losing power at every step of a save.
- `tests/run.sh` tests the MP3 decoder and the paired list.
- `uv run tools/make_fonts.py` rebuilds `src/font_data.c` from the fonts.

| File | Job |
|---|---|
| `main.c` | Startup, the main loop, typed commands |
| `app.c` | Play, pause and volume; connects the parts below |
| `ui.c` | Screens, buttons and settings |
| `light.c` | What the status light shows |
| `gfx.c` | Drawing text, digits and boxes |
| `display.c` | The display, backlight and buttons |
| `headphones.c` | Finding, pairing, reconnecting, sending sound |
| `player.c` | Keeps a buffer of decoded sound filled, on the second core |
| `decoder.c` | MP3 decoding and skipping, using minimp3 |
| `card.c` | The library, saved places and settings on the card |
| `json.c` | Reads JSON a piece at a time |
| `sd.c`, `sd_port.c`, `disk.c` | The SD card itself, its wiring, and the link to the FAT library |
| `platform.c` | The clock, and small records in the Pico's own flash |
| `known.c` | The list of paired headphones |

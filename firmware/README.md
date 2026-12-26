# Player firmware

For the Raspberry Pi Pico 2 W with a Pimoroni Pico Display Pack 2.0. It pairs with
Bluetooth headphones and plays the podcasts the Mac app put on its card, using the screen
and buttons or by typing over USB.

The [main page](../README.md) explains how to set it up and use it. This one has the details.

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

## Books

Books on the first screen lists series and single books. A book has Resume (or Play),
Chapters and Start over. While it plays, hold X for the next chapter and Y for the previous
one; Y first goes to the start of the current chapter if more than 5 seconds into it.

After a pause of 5 minutes or more, or on returning to a book, it starts 10 seconds earlier,
but not before the start of the chapter. At the end, A plays the next book in the series.
The sleep timer can be set to Chapter, which for a podcast means the end of the episode.

The player also reads books from `/Podcasts/_books`, where the Mac app first put them. The
next sync moves them to `/Books`. `src/card.c` reads the files, which the design in
`docs/superpowers/specs/2026-12-25-audiobooks-design.md` describes. Over USB, `books` lists
them, `book 1` plays one, `chapter 1` and `chapter -1` move, and `status` shows free memory.
A new feature must leave at least 30 KB free with earbuds connected.

## Player info

The last line of Settings shows free card space and memory, how often the sound ran out
(gaps) since the player started, the earbuds, and when the firmware was built. The free card
space is worked out from the card's file table a little at a time, so that sound does not skip.

## Connect to Mac

Choose Connect to Mac on the first screen, with the USB cable in. Playing stops, places and
settings are saved, and the card appears on the Mac like a USB stick. Press `s` in podsync, which
ejects it when done; the player then reads the card again. Pressing B twice takes the card back
without ejecting, which can lose what was still being copied. Unplugging does the same.

The Pico's USB is slow, a little under 1 MB a second: about half a minute for an hour of podcasts,
and 6 to 15 minutes for a book. A card reader is much quicker for many books.

Typing `mac look` lends the card without letting the Mac change anything.

`src/usb_card.c` passes data between USB and the card, which the second core uses, and
`src/usb_drive.c` is what the Mac sees. The drive is always there but, like an empty card reader,
holds nothing until it is asked for, so typed commands keep working throughout.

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

## Logo

At start-up the logo slides in, with its reels turning, until the card has been read, for at
least 2.5 seconds. It comes back after a minute without a button press (Logo after, in
Settings), and the screen goes dark after 20 minutes. Any of the four screen buttons brings
the screen back and does nothing else. Playing counts as use, so both times start when it
stops; a screen that is already dark stays dark if the earbuds start it.

Playing screen, in Settings, chooses what the screen does 30 seconds after the last button press
during playing: stay on, dim or turn off. A button press on a dimmed screen works at once; on a
dark screen, the first press only brings it back.

The picture is `assets/logo.svg`. After changing it, run `uv run tools/make_logo.py`, then
`uv run tools/make_logo_gif.py` for the moving picture on the main page.

## Sound bars

While an episode plays, 16 bars follow the sound, from low pitch to high. They adjust to how
loud each recording is and ignore the volume. Settings turns them off, which brings back the
big clock. Earbuds play sound a little after it is sent, so the bars wait 200 ms; type
`delay 250` to try another time. To keep it, change `SPECTRUM_DELAY_MS` in `spectrum.h`.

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
| `spectrum.c` | Measures the sound for the bars |
| `gfx.c` | Drawing text, digits and boxes |
| `display.c` | The display, backlight and buttons |
| `headphones.c` | Finding, pairing, reconnecting, sending sound |
| `player.c` | Keeps a buffer of decoded sound filled, on the second core |
| `decoder.c` | MP3 decoding and skipping, using minimp3 |
| `card.c` | The library, saved places and settings on the card |
| `json.c` | Reads JSON a piece at a time |
| `logo.c` | The moving logo |
| `usb_card.c`, `usb_drive.c` | Lending the card to the Mac |
| `sd.c`, `sd_port.c`, `disk.c` | The SD card itself, its wiring, and the link to the FAT library |
| `built.c` | When this firmware was built |
| `platform.c` | The clock, free memory, and small records in the Pico's own flash |
| `known.c` | The list of paired headphones |

<p align="center"><img src="firmware/assets/logo.gif" width="480" alt="The PicoPodcast logo: a floppy disk with a cassette for a label, its reels turning"></p>

# PicoPodcast

A small pocket player for podcasts and audiobooks, built on a Raspberry Pi Pico 2 W. It plays
to Bluetooth earbuds, remembers your place in everything, and needs no phone or internet.

It comes in two parts:

- **The player:** a Pico with a color screen, four buttons and a microSD card.
- **podsync:** an app for the Mac's terminal that downloads podcasts, converts audiobooks and copies them to the player.

![The player's first screen, a list of episodes, and an episode playing with sound bars](docs/images/player-podcasts.png)

## What it does

- Podcasts, with autoplay through a show, and bars that move with the sound.
- `.m4b` audiobooks, with covers, chapters and series.
- A saved place in every episode and book, which goes both ways between the player and the Mac.
- A sleep timer that can stop at the end of the chapter.
- Syncing over the USB cable or with a card reader.

## What you need

<p align="center"><img src="docs/images/photo-player.jpg" width="560" alt="The wired player: the display and a Pico 2 W on an expander board, with the card reader and a volume button on jumper wires"></p>

The whole player, on an expander board until it gets a case: the display at the top, the Pico below
it, the card reader at the left, and one of the two volume buttons at the bottom.

| Part | How many | Price | Notes |
|---|---|---|---|
| Raspberry Pi Pico 2 W, with header pins | 1 | | Must be the 2 W, for its speed, memory and Bluetooth |
| [Pimoroni Pico Display Pack 2.0](https://shop.pimoroni.com/products/pico-display-pack-2-0) | 1 | $21 | 320 x 240 screen, four buttons and the status light |
| Pico-Quad-Expander board | 1 | | The Pico and display plug into it, leaving pins free for the rest |
| microSD card reader, SPI, 3.3 V | 1 | | Pins marked 3v3, CS, MOSI, CLK, MISO and GND |
| microSD card, FAT32 | 1 | | 32 GB holds about 1,000 hours |
| Small push buttons | 2 | | Optional, for volume |
| Jumper wires | 6, and 4 for the buttons | | |
| Micro-USB cable | 1 | | One that carries data, not only power |
| Bluetooth earbuds or headphones | 1 | | Tested with EarFun Free 2S |

You also need a Mac, for podsync and to build the firmware, and a soldering iron if the Pico or
card reader comes without its pins attached.

**To run it from a battery.** These are optional. See [Add a battery](#add-a-battery).

| Part | Notes |
|---|---|
| TP4056 USB-C charger board with battery protection | The kind with B+, B-, OUT+ and OUT- pads |
| 3.7 V lithium battery, one cell | Tested with a 2000 mAh MakerFocus. These boards usually charge at 1 A, too much for a small battery |
| Slide switch, three pins | Turns the player off |
| 1N5817 Schottky diode | Keeps the Pico's USB power out of the battery. 1N5818 and 1N5819 also work |

The Pimoroni Pico LiPo 2 XL W ($23) would do all of this on one board, in place of the Pico 2 W.
It has not been tried.

Prices are Pimoroni's in December 2026, before shipping.

## Set it up

### 1. Wire the card reader

Do this with the USB cable unplugged.

| Card reader | Pico |
|---|---|
| CS | GP9 (physical pin 12) |
| CLK (or SCK) | GP10 (physical pin 14) |
| MOSI | GP11 (physical pin 15) |
| MISO | GP28 (physical pin 34) |
| 3V3 | 3V3(OUT) (physical pin 36) |
| GND | GND (physical pin 38) |

<p>
<img src="docs/images/photo-reader.jpg" width="49%" alt="The back of the card reader with six jumper wires on its marked pins">
<img src="docs/images/photo-wiring.jpg" width="49%" alt="The other ends of the wires on the expander, either side of the Pico">
</p>

For volume buttons, connect one between GP1 (pin 2, louder) and ground, and the other between
GP4 (pin 6, quieter) and ground. They need no resistors.

<p><img src="docs/images/photo-button.jpg" width="49%" alt="A small push button with a jumper wire soldered to each leg"></p>

### 2. Get the code and tools

With [Homebrew](https://brew.sh) installed:

```
brew install cmake ninja picotool ffmpeg uv
brew install --cask gcc-arm-embedded
git clone https://github.com/hykgoml/picopodcast.git
git clone --branch 2.3.1 --recurse-submodules https://github.com/raspberrypi/pico-sdk.git
```

### 3. Put the firmware on the Pico

From the folder that holds both downloads:

```
export PICO_SDK_PATH="$PWD/pico-sdk"
cd picopodcast/firmware
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
ninja -C build
```

Hold the Pico's BOOTSEL button while you plug in its USB cable, then let go and run:

```
picotool load -x build/player.uf2
```

The logo slides in and the player starts. For later updates, use `picotool load -f -x
build/player.uf2`, without the button. Updating keeps your paired earbuds.

### 4. Set up the card

1. Put the microSD card in the Mac. If it is not FAT32, erase it in Disk Utility as
   **MS-DOS (FAT)**. This deletes everything on it.
2. Start podsync:
   ```
   cd picopodcast/mac
   uv run podsync
   ```
3. Press `4`, then `d`, and choose the card.

### 5. Add something to listen to

- **Podcasts:** press `1`, then `i` to import the shows you follow in Apple Podcasts, or `a` to add one.
- **Books:** press `2`, then `a`, and choose an `.m4b` file or a folder of them. Tick the ones you want with space.

Press `s` to sync. When the banner says you can unplug, move the card to the player.

### 6. Pair your earbuds

Put them in pairing mode. The player starts looking by itself if it has none; otherwise choose
**Earbuds**, then **Pair new earbuds**. Pick yours from the list and press A.

## Use the player

The corners of the screen say what the button beside each one does.

| Button | In lists | While playing |
|---|---|---|
| **A**, top left | Open | Play or pause |
| **B**, bottom left | Back | Back |
| **X**, top right | Up | Skip forward. Hold: louder, or the next chapter of a book |
| **Y**, bottom right | Down | Skip back. Hold: quieter, or the previous chapter of a book |

![A series of books, a book with its cover, and a book playing](docs/images/player-books.png)

After a long pause, a book starts 10 seconds earlier so that you can pick up the thread. At the
end, it offers the next one in the series.

![A list of chapters, syncing over USB, and the Player info screen](docs/images/player-more.png)

**When it is not playing,** the logo appears after a minute and the screen goes dark after 20
minutes. The first press of any of the four buttons only brings the screen back.

**Settings** has skip lengths, volume limit, brightness, sleep timer, status light and sound bars.
**Playing screen** can dim the screen, or turn it off, 30 seconds into playing, to save power.
**Player info**, its last line, shows free space and how the player is doing.

## Use podsync

Keys `1` to `4` switch tabs, and the bottom line shows what each key does.

**Choose** picks episodes. A tick means it will be on the player after the next sync. The newest 3
unplayed episodes of each show are ticked for you; `+` and `-` change how many.

![podsync's list of podcasts and episodes](docs/images/podsync-choose.png)

**Books** groups audiobooks by series. Ticked books are converted while the app is open, about 15
seconds for each hour of sound. Your own files are never changed.

![podsync's list of books](docs/images/podsync-books.png)

**On player** shows what is on the card and what the next sync will change.

**Player settings** changes the player's settings from the Mac.

![podsync's player settings](docs/images/podsync-settings.png)

### Sync over USB

1. Plug the player into the Mac, with its card inside, and choose **Connect to Mac** on its first
   screen. The Mac cannot see the card until you do.
2. Press `s` in podsync. If you pressed it first, it waits and starts by itself.
3. Wait until the banner says that you can unplug.

![podsync's banner while it copies a book](docs/images/podsync-syncing.png)

USB takes about half a minute for each hour of podcasts, and 6 to 15 minutes for a book. A card
reader is much quicker for many books.

## Add a battery

This wiring works on one player so far. Unplug both USB cables first, and connect the battery last.

![Battery wiring: OUT+ goes to the switch's middle pin, a switch end pin through the diode to VSYS (pin 39) with the stripe towards the Pico, OUT- to GND (pin 38), and the battery to B+ and B-](docs/images/battery-wiring.svg)

- **Do not leave out the diode.** Without it, the Pico's USB power can reach the battery and bypass the charger.
- **Take ground from OUT-, not B-.** B- bypasses the battery protection.
- **Check the battery with a meter.** Not every battery has red as positive, and connecting it backwards can destroy the board.
- **Never let the battery's wires touch.** If you have to cut them, cut one at a time.
- **Insulate it.** Keep the battery away from solder points and sharp edges.

Before you connect the battery, check the diode: plug in the Pico's USB cable, turn the switch on,
and measure from OUT+ to OUT-. It should be well below the voltage at VSYS. If it is about the
same, the diode is backwards or faulty.

If OUT+ reads 0 V once the battery is connected, plug the charger board into USB-C for a moment to
wake its protection.

The charger board's USB-C port only charges. Syncing still uses the Pico's own port. Charge with
the switch off, so the board can tell when the battery is full.

## If something goes wrong

| Problem | Try |
|---|---|
| podsync says "not connected" or "Waiting for your player" | A card inside the player is only visible to the Mac after you plug in the player's USB cable **and** choose **Connect to Mac** on it. Some USB cables only carry power, so try another if nothing happens |
| Orange light, or "No card" | Check that the card is in and FAT32, then the wiring |
| "No podcasts yet" | Tick some episodes in podsync and sync |
| A book says "to convert" | Leave podsync open until it says "to add", then sync again |
| Earbuds do not connect | Take them out of their case, then choose them under Earbuds |
| Skips in the sound | Look at Sound in Player info. Above 0 gaps, the player ran out of sound; at 0, suspect Bluetooth |

## Good to know

- This is a hobby project, tested with one player and one pair of earbuds (EarFun Free 2S).
- It runs from USB power or [a battery you add](#add-a-battery). It does not show how much charge is left.
- Books with copy protection cannot be imported.
- The player shows up to 1,000 episodes from 200 shows, and 200 books.

## More detail

- [The firmware](firmware/README.md): wiring, typed commands, tests and what each file does
- [podsync](mac/README.md): every key, and trying it without a player
- [Designs](docs/superpowers/specs): how the card, syncing and books work
- [Licenses of the fonts](firmware/third_party/fonts/LICENSES.txt)

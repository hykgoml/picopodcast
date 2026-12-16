# Player firmware

For the Raspberry Pi Pico 2 W. Stage 1: pairs with Bluetooth headphones and plays a
spoken test clip. It is controlled by typing over USB. The screen, card and settings
come later.

Needs CMake, Ninja, the Arm GNU toolchain, picotool, ffmpeg, and Pico SDK 2.3.1 with
its submodules.

```
export PICO_SDK_PATH=/path/to/pico-sdk
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release
ninja -C build
picotool load -f -x build/player.uf2
```

To control it, run `screen /dev/cu.usbmodem*` and type `help`. Leave with Ctrl-A, K, Y.

`tests/run.sh` tests the MP3 decoder and the paired list on the Mac.

| File | Job |
|---|---|
| `main.c` | Commands, volume, play and pause |
| `headphones.c` | Finding, pairing, reconnecting, sending sound |
| `player.c` | Keeps a buffer of decoded sound filled, on the second core |
| `decoder.c` | MP3 decoding and skipping, using minimp3 |
| `known.c` | The list of paired headphones |

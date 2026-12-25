#!/bin/sh
# Runs the tests that do not need the player.
set -e
cd "$(dirname "$0")/.."
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
tools/make_clip.sh "$tmp/clip.mp3"
ffmpeg -nostdin -v error -i "$tmp/clip.mp3" -f s16le "$tmp/clip.raw"
cc -std=c11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -Isrc -isystem third_party \
    tests/test.c src/decoder.c src/known.c src/light.c src/spectrum.c -o "$tmp/test"
"$tmp/test" "$tmp/clip.mp3" "$tmp/clip.raw"

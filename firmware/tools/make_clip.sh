#!/bin/sh
# Makes a spoken test clip with the same audio settings as mac/src/podsync/audio.py.
set -e
out="$1"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/text" <<'TEXT'
This is a test of your podcast player. The sound you are hearing was stored as an M P 3 file, decoded on the Pico, and sent to your headphones over Bluetooth.
If the words are clear, with no clicks, gaps, or changes in pitch, then playback is working. Try the skip buttons now. Skipping back should repeat a few seconds, and skipping forward should jump ahead.
Now a short count, so that you can tell where you are. One. Two. Three. Four. Five. Six. Seven. Eight. Nine. Ten. Eleven. Twelve. Thirteen. Fourteen. Fifteen. Sixteen. Seventeen. Eighteen. Nineteen. Twenty.
That was the count. If you take the headphones off, playback may pause by itself, because some headphones send a pause command when they are removed. Put them back on, and it should carry on from the same place.
This is the end of the test clip. Thank you for listening.
TEXT
say -f "$tmp/text" -o "$tmp/clip.aiff"
ffmpeg -nostdin -v error -y -i "$tmp/clip.aiff" -ac 1 -ar 44100 -c:a libmp3lame -b:a 64k \
    -id3v2_version 3 -metadata title="Test clip" -metadata artist="Podcast Player" -f mp3 "$out"

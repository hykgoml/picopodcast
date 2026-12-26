# Podcast Player: Mac Sync TUI and Card Contract

Date: 2026-12-15
Status: approved

## Goal

A terminal app on macOS that manages podcast subscriptions and syncs episodes
to a standalone, Bluetooth-only podcast player built on a Raspberry Pi
Pico 2 W.

The project has two sub-projects:

1. **This spec:** the Mac app, and the card layout both sides share.
2. **Later spec:** player firmware (C/C++ with the Pico SDK), including USB drive
   mode, Bluetooth playback, controls and progress tracking. Its first milestone,
   playing a test sound through the user's own headphones, is done.

This spec is complete when the app can sync to a mounted FAT32 card or a local
folder. It does not depend on the firmware.

## Hardware context

Bluetooth playback was tested on 2026-12-15: BTstack's `a2dp_source_demo`, built
with Pico SDK 2.3.1 for `pico2_w`, played its built-in tune through EarFun Free
2S earbuds (SBC, 44.1 kHz). One reconnect failed with a missing pairing key
(0x63) until the Pico's saved keys were deleted and the earbuds paired again, so
the firmware needs a way to forget and re-pair headphones. The display and card
reader have not been tested.

| Part | Role | Pins |
|---|---|---|
| Raspberry Pi Pico 2 W (already owned) | RP2350, 520 KB RAM, 4 MB flash, Bluetooth | |
| Pico Display Pack 2.0 | 320x240 LCD, four buttons, RGB LED | GP6-8, GP12-20 |
| Generic 3.3 V SPI microSD breakout (already owned) | Episode storage, on SPI1 | GP9 (CS), GP10 (SCK), GP11 (TX), GP28 (RX) |

Audio goes only to Bluetooth headphones or speakers (A2DP source). There is no
speaker or wired output. Power comes from a USB power bank, so there is no
battery gauge or power switch, and power can be lost at any moment. The firmware
must save progress in a way that survives this.

The LilyGO T-Embed considered first was rejected because the ESP32-S3 has no
Bluetooth Classic.

## Decisions

| Topic | Decision |
|---|---|
| Transfer | Player exposes its card as a USB drive; the app copies files |
| Selection | Automatic newest-N per show, with episodes and shows ticked by hand |
| Audio output | Bluetooth only |
| Audio files | Every episode converted to mono MP3, 64 kbps CBR, 44.1 kHz |
| Adding shows | Name search, feed URL, OPML import, Apple Podcasts import |
| App stack | Python 3.12, `uv`, Textual, httpx, feedparser, SQLite, ffmpeg |

## Components

Code lives in `mac/`, as a Python package named `podsync`. `firmware/` is
reserved for the second sub-project.

| Module | Responsibility | Depends on |
|---|---|---|
| `feeds` | Search, fetch and parse feeds, parse OPML | network |
| `library` | Store shows, episodes and their state | SQLite |
| `selection` | Decide which episodes belong on the player | nothing (pure functions) |
| `audio` | Download and convert episodes, manage the cache | network, ffmpeg |
| `device` | Find the player, read progress, plan and apply a sync | filesystem, `diskutil` |
| `tui` | Display state and start operations | all of the above |

Only `tui` depends on Textual. Other modules report progress through callbacks.

Local data:

- Database: `~/Library/Application Support/podcast-player/library.db`
- Converted audio: `~/Library/Caches/podcast-player/`

## Feeds

- Name search uses Apple's public podcast directory, which needs no account.
  Search terms are sent to Apple only when the user runs a search.
- Apple Podcasts import reads the shows followed on this Mac from its local
  database, read-only. If a stored feed address fails, the app asks Apple's
  directory for the show's current one.
- Feed refresh uses ETag and Last-Modified headers when available.
- An episode without an audio enclosure is ignored.
- Episode identity is the feed's GUID, or the enclosure URL if there is no GUID.
- Episode ID is the first 16 hex characters of
  `sha256(feed_url + "\n" + identity)`, using the URL originally subscribed to.
- Feed URLs can contain private tokens. They stay in the local database and are
  never written to the card or to logs.

## Selection rules

Each show has a limit, default 3. The desired set for a show is:

1. all pinned episodes, and unfinished episodes added by hand; plus
2. the first `limit` other unfinished episodes, taking episodes that are on the
   player and in progress first, then the newest, less any left out by hand.

A show that is turned off has an empty desired set but keeps its choices.

Consequences:

- Pinned episodes do not count toward the limit and remain after being finished.
- A new release does not displace an episode the user is partway through.
- Finishing an episode makes room for the next newest unplayed one, which may be
  older than the one finished.
- Leaving an episode out does not bring in an older one in its place.
- An episode is pinned, added, left out, or none of these, never two at once.
- Unsubscribing removes all of that show's episodes, including pinned ones, at
  the next sync. The app asks for confirmation first. Records of what was copied
  to the player survive until those files are removed.

In progress means a saved position above zero and not finished. The player sets
`finished`; the app treats it as permanent.

## Card contract

The card must be FAT32. All managed content is under `/podcasts`.

```
/podcasts/device.json
/podcasts/library.json
/podcasts/progress.json
/podcasts/settings.json
/podcasts/player.json
/podcasts/<show folder>/<YYYY-MM-DD> <episode title> [<short-id>].mp3
```

For example: `/podcasts/Show A/2026-12-14 Episode 120 [fedcba98].mp3`.

- A show's ID is the first 16 hex characters of `sha256(feed_url)`.
- `short-id` is the first 8 characters of the episode ID. The date is omitted if
  unknown.
- Titles in paths are converted to ASCII, stripped of characters FAT32 forbids
  and of leading or trailing dots and spaces, and cut to 80 characters. An empty
  result becomes `Show` or `Episode`. Full titles are kept in `library.json`.
- If two shows would share a folder name, ignoring case, the later one gets the
  first 8 characters of its show ID appended in brackets.
- Folder and file names are chosen once and stored in the database. Later title
  changes in a feed do not rename anything.

Each MP3 has ID3v2.3 tags: title, date, and the show name as artist and album.

JSON is UTF-8. Each file has a `version`
field, initially 1. A reader that finds an unsupported version must stop and
report it rather than overwrite the file.

`device.json` is written once, during setup:

```json
{"version": 1, "device_id": "a uuid", "name": "Podcast Player"}
```

`library.json` is written only by the Mac. Shows are sorted by title and
episodes newest first:

```json
{
  "version": 1,
  "shows": [{
    "id": "0123456789abcdef",
    "title": "Show A",
    "episodes": [{
      "id": "fedcba9876543210",
      "title": "Episode 120",
      "path": "Show A/2026-12-14 Episode 120 [fedcba98].mp3",
      "published": "2026-12-14",
      "duration_s": 3120,
      "size_bytes": 24960000,
      "pinned": false
    }]
  }]
}
```

`path` is relative to `/podcasts`. `published` may be null.

`progress.json` is written only by the player. It may be absent:

```json
{
  "version": 1,
  "cleared": 0,
  "current": "fedcba9876543210",
  "episodes": {
    "fedcba9876543210": {"position_s": 845, "finished": false}
  }
}
```

`current` is the episode played last, and may be absent. The app ignores it.

The player writes `progress.new`, removes `progress.json`, then renames the new file.
If `progress.json` is absent or, on the player, damaged, `progress.new` is read instead,
so losing power at any moment keeps the old or the new places. `player.json` is
written the same way, through `player.new`.

It has no timestamps because the player has no reliable clock. The player
plays only files listed in `library.json` and ignores all others.

`cleared` is the last `clear_progress` request the player acted on (see below).
The app ignores the file while it differs from the number requested, so old
positions do not return after a clear.

`settings.json` is written only by the Mac:

```json
{
  "version": 1,
  "settings": {
    "skip_back_s": 15, "skip_forward_s": 30, "max_volume": 80, "brightness": 75,
    "screen_timeout_s": 60, "autoplay": true, "sleep_timer_min": 0, "status_light": 1,
    "sound_bars": 1, "screen_while_playing": 0
  },
  "requests": {"pair_headphones": 0, "forget_headphones": 0, "clear_progress": 0}
}
```

Zero means never for the screen timeout and off for the sleep timer. The status light is
0 for off, 1 for low and 2 for high. The sound bars are 0 for off and 1 for on. Requests are
counters. The player keeps the last number it handled in its own flash, acts once
when it sees a different one, and then reports it. A new player starts at 0.

`player.json` is written only by the player, and may be absent:

```json
{
  "version": 1,
  "headphones": [{"name": "EarFun Free 2S", "working": true}],
  "handled": {"pair_headphones": 0, "forget_headphones": 0, "clear_progress": 0},
  "settings": {"skip_back_s": 15},
  "settings_seen": {"skip_back_s": 15},
  "volume": 70
}
```

`settings` holds every setting as the player last used it, and `settings_seen` what
`settings.json` said at that time (both shortened above). A setting that has since
changed in `settings.json` wins; otherwise the player keeps its own. The app ignores
these two and `volume`.

Headphones are listed most recently used first. `working` is false if they must be
paired again. No Bluetooth addresses or keys are written.

### Headphones: requirements for the firmware

Pairing must never need the Mac. The player's own menu must:

- show whether headphones are connected now, and to which pair;
- list paired headphones, and connect to or forget any one of them;
- pair a new pair: search, list what is found, choose, and play a test sound;
- keep existing pairings when a new one is added;
- open pairing by itself if nothing is paired;
- if stored pairing keys are rejected (seen in testing as error 0x63), say so and
  offer to pair again instead of retrying forever.

The Mac app shows the last report and can request pairing or forgetting at the
player's next start. It cannot see a live Bluetooth connection, because the card
is either in use by the player or mounted on the Mac.

## Device setup

The app lists mounted removable volumes and the user chooses one. It then
writes `device.json` and remembers the `device_id`. If the card already has a
`device.json`, the app offers to adopt it. Adoption scans
`/podcasts` for MP3s one folder deep whose names end in ` [<8 hex>].mp3`, shows
how many it found and, once confirmed, records them as managed by the app. It
matches them to known episodes by show folder and short ID. It does not trust
paths read from the card's `library.json`. Later syncs may then keep, replace or remove them.

The app never formats a card. If the card is not FAT32, it explains the problem
and stops. It syncs only to a volume whose `device_id` it remembers.

For development, `--player-path DIR` uses a folder as the player. It
creates `device.json` if absent, remembers its ID automatically, and skips the
volume, format and eject steps.

## Sync

**Prepare.** Sync uses the episodes already in the database; it does not refresh
feeds. The status line shows when feeds were last refreshed.

1. If the player is connected, read `progress.json` and save it to the database.
2. Compute the desired set.
3. Download and convert desired episodes missing from both cache and player.

Downloads and conversions can finish without the player connected. The sync then
waits for the player, reads progress, recomputes the desired set, and repeats
step 3 for anything newly desired.

An episode that fails to download or convert is left out of this sync and shown
in the plan as failed. Planned removals still go ahead.

**Plan.** Compare the desired set with the files on the card. A file counts as
present only if its size matches the database. Show additions, removals and
space needed, and ask for confirmation. Free space plus space recovered by
removals must cover the additions and a 50 MB reserve; otherwise refuse and
suggest lowering limits or removing pins.

**Apply.**

1. Remove leftover `.part` files that match the managed naming pattern.
2. Write `library.json` listing only episodes that are staying.
3. Delete removed episodes.
4. Copy each new episode to its final name plus `.part`, flush it, check its size,
   then rename it.
5. Write the final `library.json`.
6. Flush and eject with `diskutil eject`, then report that unplugging is safe.

Before applying, the app reads progress again; if the desired set has changed it
makes a new plan and asks again. While applying, it checks before each change
that the same card is still connected. Paths are compared ignoring case.

The app deletes only episodes recorded in its database as copied to or
adopted from this `device_id`, and partial files it can identify. It records each copy before
starting it, so an interrupted copy is still recognized. Other files are never
touched.

`library.json` is written to a temporary file and renamed. If it is missing or
corrupt, the app rebuilds it from the database and the files on the card.

Cached audio is deleted once its episode leaves the desired set.

## Interface

Three tabs, status lines and a key bar. "Choose" has a show list, an episode table
and a running total of hours and space. "On player" lists what is on the card and
what the next sync will change. "Player settings" has the settings, the
headphones last reported, and the resets.

| Key | Action |
|---|---|
| `a` | Add a show by search, URL or OPML |
| `i` | Import followed shows from Apple Podcasts |
| `u` | Unsubscribe, with confirmation |
| `r` | Refresh all feeds |
| `+` / `-` | Change the show's limit |
| `1` / `2` / `3` | Switch tabs |
| Space | Tick or untick a show or episode |
| `/` | Filter the current list |
| `p` | Always keep an episode, even when finished |
| Left / Right, Enter | Change a setting; run a reset, with confirmation |
| `w` | Send settings to the player without syncing podcasts |
| `d` | Set up a player |
| `s` | Sync |
| `q` | Quit, with confirmation during a sync |

Episode states are shown in words: on player, to add, to remove, always keep, in
progress, finished, error. Network, conversion and copy work runs in
the background so the interface stays responsive.

## Error handling

| Situation | Behavior |
|---|---|
| Feed fails to refresh | Mark the show, keep existing episodes, continue |
| Download or conversion fails | Mark the episode, continue, retry next sync |
| Player unplugged during sync | Stop and report; next sync cleans up and resumes |
| `progress.json` corrupt | Warn, keep known progress, do not modify the file |
| Not enough space | Refuse before changing the card |
| Eject fails | Say files are copied but the card is not yet safe to unplug |
| ffmpeg missing | Explain how to install it at startup |

## Testing

- `selection`: unit tests for every rule above.
- `feeds`: sample RSS and OPML files, with a stub HTTP transport.
- `audio`: convert a short generated tone and verify format and duration.
- `device`: temporary folders, including interruption after each apply step,
  corrupt JSON, low space, and proof that unrelated files survive.
- `tui`: Textual's test driver for main flows.
- Manual: sync to the real card in a reader and confirm it mounts and ejects.

Automated tests use no live network and no real device.

## Out of scope

Firmware, Wi-Fi sync, playback on the Mac, chapters, artwork, streaming,
feeds requiring a username and password, and platforms other than macOS.

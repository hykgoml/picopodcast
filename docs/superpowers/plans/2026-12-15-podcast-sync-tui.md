# Podcast Sync TUI Implementation Plan

> **For agentic workers:** Use superpowers:executing-plans to implement this plan task by task. Steps use checkbox (`- [ ]`) syntax.

**Goal:** A macOS terminal app that subscribes to podcasts and syncs episodes to the player's card.

**Architecture:** Small modules with no UI dependency (naming, library, selection, feeds, audio, card, sync, volumes), joined by a `Service` class that takes progress callbacks and a stop event. The Textual app only displays state and runs `Service` calls in worker threads.

**Tech Stack:** Python 3.12, uv, Textual 8, httpx, feedparser, SQLite, ffmpeg, pytest.

**Spec:** `docs/superpowers/specs/2026-12-15-podcast-sync-tui-design.md`

All commands run from `mac/`. For every task: write the listed tests, run `uv run pytest tests/<file> -q` and see them fail, implement, see them pass, commit.

## Files

| File in `mac/src/podsync/` | Responsibility |
|---|---|
| `models.py` | `Show`, `Episode` dataclasses |
| `naming.py` | IDs, FAT-safe names, managed-file pattern |
| `library.py` | SQLite storage, thread-safe |
| `selection.py` | Pure selection rules |
| `feeds.py` | Fetch, parse, search, OPML |
| `audio.py` | Download, convert, cache |
| `card.py` | Card contract: the three JSON files, scan, free space |
| `sync.py` | Build and apply a sync plan |
| `volumes.py` | `diskutil`: list, find player, eject |
| `service.py` | Joins the above into user-level operations |
| `tui.py`, `__main__.py` | Textual app and command line |

The spec's `device` module is split into `card`, `sync` and `volumes`.

## Design decisions made while planning

- **Copy records hold device, path and size, not an episode.** Episodes are matched by show folder and short ID when planning. Records therefore survive unsubscribing, and adoption works before shows are subscribed.
- **A failed file check means replace.** A managed file with the wrong size is planned as a removal plus an addition.
- **An unowned file at a target path blocks that episode** and is reported as a failure; it is never overwritten.
- **Errors never include URLs**, because feed URLs can hold private tokens.
- **Downloads are untrusted.** ffmpeg runs with `-protocol_whitelist file,pipe`, so a disguised playlist cannot make it fetch anything.

### Task 1: Names and IDs
Files: `models.py`, `naming.py`, `tests/test_naming.py`
- [ ] Tests: IDs match the spec's hashes; forbidden characters, accents, long and empty titles; pattern accepts managed names and rejects others
- [ ] Implement, pass, commit

### Task 2: Library
Files: `library.py`, `tests/test_library.py`
- [ ] Tests: folder collision ignoring case; refresh keeps filename and state; pin and skip exclude each other; finished is permanent; copies survive unsubscribe
- [ ] Implement, pass, commit

### Task 3: Selection
Files: `selection.py`, `tests/test_selection.py`
- [ ] Tests: one per rule and consequence in the spec
- [ ] Implement, pass, commit

### Task 4: Feeds
Files: `feeds.py`, `tests/test_feeds.py`
- [ ] Tests with `httpx.MockTransport`: parsing, missing GUID, missing enclosure, 304, HTTP error without URL, search, nested and duplicate OPML
- [ ] Implement, pass, commit

### Task 5: Audio
Files: `audio.py`, `tests/test_audio.py`
- [ ] Tests: convert a generated stereo tone and probe it; bad audio fails and leaves nothing behind; a playlist is refused; stop event; cache pruning
- [ ] Implement, pass, commit

### Task 6: Card and sync
Files: `card.py`, `sync.py`, `tests/test_sync.py`
- [ ] Tests: first sync; repeat sync is a no-op; removal; wrong size replaced; low space refused; interruption at each apply step then recovery; corrupt and newer-version JSON; unrelated files survive; adoption
- [ ] Implement, pass, commit

### Task 7: Volumes and service
Files: `volumes.py`, `service.py`, `tests/test_service.py`
- [ ] Tests: non-FAT32 refused; only a remembered device is found; full offline flow from feed to card; finished episodes replaced on the next sync
- [ ] Implement, pass, commit

### Task 8: TUI and command line
Files: `tui.py`, `__main__.py`, `tests/test_tui.py`, `README.md`
- [ ] Tests with Textual's pilot: add a show, pin and skip, change limit, cancel unsubscribe, sync to a folder
- [ ] Implement, pass, commit

### Task 9: Verify
- [ ] Full test run
- [ ] Try it on one real feed with `--player-path` and a temporary folder and data directory
- [ ] Independent code review against the spec; fix findings

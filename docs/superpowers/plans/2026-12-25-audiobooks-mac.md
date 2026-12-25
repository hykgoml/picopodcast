# Audiobooks: Mac App Implementation Plan

> **For agentic workers:** Use superpowers:executing-plans to implement this plan task by task. Steps use checkbox (`- [ ]`) syntax.

**Goal:** Import, manage, convert and sync M4B audiobooks from the Mac app.

**Architecture:** `m4b` reads files, `books` holds the rules, `library` stores books beside podcasts, and a self-contained `BooksPane` widget is the new tab. Conversion and card work extend `audio`, `card` and `sync`.

**Tech Stack:** as the podcast app; `ffprobe` comes with ffmpeg.

**Spec:** `docs/superpowers/specs/2026-12-25-audiobooks-design.md`

The player firmware gets its own plan after Part 2, when real card files exist to build against.

Commands run from `mac/`. For every task: write the tests, see them fail, implement, see them pass. Run everything with
`uv run --with pytest-xdist pytest -q -n 6`. Commit only when the user asks. Never open the user's real library while testing: use `--data-dir`.

## Files

| File in `mac/src/podsync/` | Change |
|---|---|
| `m4b.py` | New: probe a file; title, author, series, number, chapters |
| `books.py` | New: find files, compare with the library, order and group |
| `books_tab.py` | New: `BooksPane`, the tab and its keys |
| `display.py` | New: table and text helpers moved out of `tui.py`, shared by both tabs |
| `models.py` | `Book`, `Chapter` |
| `library.py` | `books` table and its operations; clearing history covers books |
| `dialogs.py` | Folder entry, edit form; `PickScreen` takes a heading and note |
| `tui.py` | Four tabs |
| `book_files.py` | New: make a book's three files, and manage their cache |
| `converter.py` | New: background threads that convert wanted books |
| `audio.py`, `card.py`, `sync.py`, `naming.py`, `service.py` | Part 2 |

## Decisions made while planning

- Chapters are stored in the library as JSON, so listing books never opens the originals.
- The pane owns its key bindings. Keys pressed in it win over the app's own, so `a`, `u`, Space and `/` need no special cases.
- A known book's file location changes only if the old file is gone, so importing a folder of spare copies does nothing.
- The "Chapter" sleep timer choice is added with the player firmware that understands it.
- Until Part 2 is done, the tab says that books cannot be copied to the player yet.

## Part 1: Import and the Books tab

### Task 1: Read an M4B
Files: `models.py`, `m4b.py`, `tests/test_m4b.py`
- [x] Tests for `guess_series` with the tags of the seven real files, `Title (Series, Book 3)`, fractions, leading zeros, a first book named after its series, and none
- [x] Tests on a generated file: tags, chapters, digit-only chapter titles, no chapters gives 30-minute parts, not audio, protected
- [x] Implement and pass

### Task 2: Store books
Files: `library.py`, `tests/test_library.py`
- [x] Tests: ID is stable and unaffected by edits; known book relinks only when its file is gone; tick, edit, finish raises the mark and zeroes the place; remove; clearing history; an existing database opens unchanged
- [x] Implement and pass

### Task 3: Find, compare, order
Files: `books.py`, `service.py`, `tests/test_books.py`
- [x] Tests: search depth, hidden files and links skipped, copies counted once, known books, unreadable ones reported, order by series and number (2 before 10), grouping
- [x] Implement and pass

### Task 4: The tab
Files: `display.py`, `dialogs.py`, `books_tab.py`, `tui.py`, `tests/test_tui.py`, `tests/test_books_tab.py`, `README.md`
- [x] Tests: import by typed, quoted and dragged paths; tick a book and a series; edit; finish; remove asks first; filter; fits 80 x 24; podcast keys unaffected
- [x] Implement and pass

### Task 5: Check on real files
- [x] Import the user's folder with a temporary `--data-dir`; compare series, numbers and chapter counts with `ffprobe`; look at the screen

## Part 2: Conversion and sync

### Task 6: Convert
Files: `audio.py`, `book_files.py`, `tests/test_book_files.py`
- [x] Tests: format; progress; cover from the file, from beside it, or plain, always 36,992 bytes with known pixel values; chapters file; original gone; stop leaves nothing; podcast pruning leaves books alone
- [x] Implement and pass

### Task 7: Card files
Files: `naming.py`, `card.py`, `tests/test_sync_books.py`
- [x] Tests: `books.json` matches the spec; managed names for all three endings and `.part`; a podcast called `_books`; places read back; marks and `cleared`; higher marks on the card win
- [x] Implement and pass

### Task 8: Sync books
Files: `sync.py`, `service.py`, `tests/test_sync_books.py`
- [x] Tests: add, keep, remove; interruption after each step then recovery; one companion file missing; low space; unready books named in the plan and not waited for; adoption; podcasts unaffected
- [x] Implement and pass

### Task 9: Background conversion and display
Files: `converter.py`, `service.py`, `books_tab.py`, `tui.py`, tests
- [x] Tests: ticking starts it, two at a time; unticking or quitting stops it; restarts at launch; states and percentages; books on the On player tab
- [x] Implement and pass

### Task 10: Verify
- [x] Full test run; convert and sync one real book to a folder with a temporary `--data-dir`; check chapter starts against the original by matching the sound
- [x] Independent review against the spec; fix findings

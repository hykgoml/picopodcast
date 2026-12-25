# Audiobooks

Date: 2026-12-25
Status: approved

## Goal

Play audiobooks from M4B files on the podcast player. The Mac app imports and manages a
library of books, grouped into series. The player shows covers and chapters and keeps
the place in every book. This adds to the
[podcast design](2026-12-15-podcast-sync-tui-design.md), whose rules apply unless changed here.

## Measured on the user's files

Seven books of one series, 11.5 to 28.7 hours each, 136 hours in all. Book 5, 23.6 hours,
arrived later and is not in the figures below.

- All are AAC-LC stereo in M4B, six at 44.1 kHz and one at 22.05 kHz, with 28 to 112
  chapters. The longest chapter is 57 minutes.
- All have a square embedded cover, 500 or 2400 pixels wide.
- Three have `SERIES` and `PART` tags. The other four give both in the album name, in two
  different orders.
- One hour of audio converts in 14 s and takes 28.8 MB. The longest book should take about
  7 minutes and 826 MB; all seven about 33 minutes one at a time, and 3.9 GB.
- The firmware uses 388,972 bytes of static RAM out of 520 KB.

## Decisions

| Topic | Decision |
|---|---|
| Audio on the card | One MP3 per book, same format as podcasts: mono, 64 kbps CBR, 44.1 kHz |
| Which books are on the player | Those ticked by hand. Finishing a book does not untick it |
| Original files | Read where they are; never changed, moved or deleted |
| Playing screen | Big cover (136 x 136) with title, chapter and clock. No sound bars, whatever that setting says |
| Clock and progress bar | Time in the current chapter; the whole book as a percentage |
| End of a book | Stops, and offers the next one in the series |

Playing the M4B directly was rejected: it would need an AAC decoder and MP4 reader in the
firmware, and files twice the size. One file per chapter was rejected because a place in
the book would then span files, with possible gaps between them.

## Mac app

### Modules

| Module | Responsibility |
|---|---|
| `m4b` (new) | Read tags, chapters and cover with `ffprobe`; guess series and number |
| `books` (new) | Import, edit, tick; decide what is wanted |
| `audio` | Also convert a book and its cover |
| `library` | New `books` table |
| `card`, `sync` | Also write `books.json` and the files of each book |
| `tui` | New Books tab |

### Import

`a` on the Books tab asks for a file or folder; dragging one into the terminal types its
path. Folders are searched at every depth, skipping hidden files and links. A list then
shows each new book with its series, number and length, all ticked for import. Below it are
the number already in the library, the number of extra copies, and any that are unreadable.

- **Identity.** A book's ID is the first 16 hex characters of
  `sha256("book\n" + title + "\n" + author + "\n" + whole seconds)`, from the tags at
  import. It never changes, even if the details are edited. Copies of a book in several folders are
  therefore one book.
- **Moved files.** Importing a known book again updates where its file is, if the old one is
  gone, and nothing else.
- **Title** is the title tag, then the album, then the file name, without the series and
  number if it includes them. **Author** is the album
  artist, then the artist. **Narrator** is the composer tag.
- **Series**, from the first of these that gives one: `SERIES` and `PART` (or
  `series-part`) tags; the `sort_album` form `Series 6 - Title`; `Series, Book 6` or
  `Series Book 6` found in the album, subtitle or title, after removing the book's own
  title; the folder name, for the number only. Numbers may be fractions, such as 1.5.
  With no series the book stands alone.
- **Chapters** come from the file. Titles that are empty or only digits become
  `Chapter N`, by position. A book with no chapters gets parts of 30 minutes, `Part 1` onward.
- **Cover** is the embedded picture, otherwise `cover.jpg` or `.png`, or a picture with the
  book's file name, in the same folder.
- Protected files (`aavd`, `drms`) are listed as "protected, cannot be converted".

### Books tab

The tabs become Choose, Books, On player and Player settings, on keys `1` to `4`. The left
list holds All, each series, and Not in a series. The table shows number, title, author,
length, space, and state: new, in progress with percentage, or finished; and on
player, to add, to remove, converting with percentage, or error. A total of hours and space
is below.

| Key | Action |
|---|---|
| `a` | Import |
| Space | Tick or untick a book, or in the left list a whole series |
| `e` | Edit title, author, narrator, series and number |
| `f` | Mark finished, or not started |
| `u` | Remove from the library, with confirmation; the original file stays, and so does the place in case the book returns |
| `/` | Filter |

### Conversion

Ticking a book starts converting it in the background, two at a time, while the app is open.
Unfinished conversions restart at the next launch. A sync never waits for them: its plan
includes the books that are ready and names those that are not.

- Audio uses the podcast settings, with a time limit of 10 minutes plus one minute per
  hour of audio. A result over 4 GB, about 149 hours, is refused.
- The cover is fitted inside 136 x 136, padded with the screen's background color. A book
  without a cover gets plain background.
- Converted files are cached in their own folder, `books`, inside the cache, which podcast
  syncs do not clean. They are deleted once the book is unticked and off the player.
- A missing original is an error on that book: "The original file has moved. Import it again."

### Places

Saved places are read at each sync, as for podcasts. The player's word is final, so a
finished book started again becomes in progress, unlike an episode. `f` sets the place to
0, changes the state on the Mac and adds 1 to the book's `mark`, described below. "Clear
listening history" also covers books, and its confirmation says so.

## Card

```
/Books/books.json
/Books/<title> [<short-id>].mp3
/Books/<title> [<short-id>].json     chapters
/Books/<title> [<short-id>].cover
```

Podcasts are in `/Podcasts`. (At first books were in `/podcasts/_books`; a sync moves them.)
The app still records their paths as `_books/...`, so a podcast whose folder would be `_books` gets its show ID appended. Older firmware ignores
all of these files.

`books.json` is written only by the Mac, at the same points in a sync as `library.json`.
Books are in display order: series and standalone books together by name, and within a
series by number.

```json
{
  "version": 1,
  "cleared": 0,
  "books": [{
    "id": "0123456789abcdef",
    "title": "The Eye of the Bedlam Bride",
    "author": "Matt Dinniman",
    "series": "Dungeon Crawler Carl",
    "number": "6",
    "path": "The Eye of the Bedlam Bride [01234567]",
    "duration_s": 96408,
    "size_bytes": 771264000,
    "mark": 0,
    "position_s": 0,
    "finished": false
  }]
}
```

`cleared` is the Mac's `clear_progress` count when the file was written. `path` has no
ending; the three files share it. `size_bytes` is the MP3 alone. It is fixed at import, so editing a book never renames
files. `series` and `number` may be null.

The chapters file is `{"version": 1, "chapters": [{"title": "Chapter 1", "start_ms": 0}]}`,
in order, the first at 0.

The cover file is 36,992 bytes: 136 rows of 136 pixels, RGB565, low byte first, no header. If it is missing or another size, that area is left plain.

`progress.json` gains one key. `current` may now also be a book's ID.

```json
"books": {"0123456789abcdef": {"mark": 0, "position_s": 41230, "finished": false}}
```

The player writes an entry for every listed book. It uses an entry only if its `mark`
equals the one in `books.json`; otherwise it takes `position_s` and `finished` from
`books.json`. The Mac likewise ignores entries with another mark. This lets the Mac change
a state, and gives a book its old place back when it returns to the card.

- **Clearing.** When the player acts on a clear request, it takes each book's place from
  `books.json` if `cleared` there equals the request, and zero otherwise. A lost
  `progress.json` therefore cannot erase places the Mac still knows.
- **Marks never go backward.** When it adopts a card, and before it writes `books.json`, the Mac
  looks for entries with a higher mark than its own, which happens if its database was
  lost. It takes that mark, place and state as its own. Places in books it does not have are
  kept until those books are imported.
- **Unread books.** If `books.json` is missing, damaged or of another version, the player keeps
  up to 200 book entries, and `current`, exactly as read, and writes them back with each
  save. A clear request sets their places to zero and keeps their marks.

A card is usable if it has podcasts or books. Each has its own state on the player, so a
card with only books works, and a damaged `library.json` does not stop books or the
reading of saved places.

Files in `/Books` named `<name> [<8 hex>]` with `.mp3`, `.json` or `.cover` are managed by
the app, as are their `.part` files. They are recorded, adopted and removed one by one,
under the same rules as episodes, and told apart by short ID and ending. A book counts as present only
if all three have the recorded sizes. Podcasts are copied before books. Space for books
counts toward the free space check.

## Player

### Screens

- **Home** gains Books, after Podcasts. Continue resumes whichever was played last.
- **Books** lists series and standalone books. A series opens its books, each with its
  number, title and time left, or New or Finished.
- **Book** shows the cover, with Resume (Play if new), Chapters and Start over. Start over
  asks first.
- **Chapters** lists titles and lengths, opening at the current one.
- **Playing** has the 136 x 136 cover at left; at right, the book title on up to three lines,
  the chapter title and the clock. The progress bar runs below. The top line shows
  `Book 6`, or the author if there is no number. The bottom line shows `Book 57%`. Text too long
  for its space ends in an ellipsis. While the volume changes it takes over the screen, as it
  does now.

The Sound bars setting affects only podcasts.

### Controls while a book plays

A, B and short presses of X and Y work as for podcasts. Holding X or Y moves to the next
or previous chapter, once per hold, instead of changing the volume, which has its own
buttons. "Previous" first goes to the start of the current chapter if more than 5 s into it.

### Behavior

- After a pause of 5 minutes or more, on returning to a book, or after power was off, play
  resumes 10 s earlier, but not before the start of the chapter.
- Skips cross chapter boundaries. The place saved is always the place in the whole book.
- At the end the book is marked finished, its place is set to 0 and playback stops,
  whatever Autoplay says. The screen offers the next book in the series, and A starts it. If it is not on the card, the
  screen says "End of book".
- Playing a finished book, or Start over, begins at 0 and makes it unfinished.
- The sleep timer gains "Chapter", stored as 1 in `sleep_timer_min`, on the player and in the
  Mac app. It pauses at the end of the chapter and saves the start of the next one as the
  place. For a podcast it means the end of the episode.

### Memory and card access

- Up to 200 books and 300 chapters each. Chapter titles are cut to 40 bytes. If there are
  more chapters, the rest play as part of the last one listed.
- Two chapter lists are held, one for the book playing and one for the book being looked at,
  and one cover. The total is about 90 KB. At least 30 KB must stay free with Bluetooth
  connected; if not, chapter titles are read from the card a page at a time.
- Chapters and covers are read by the second core as jobs, between frames of sound. A
  screen shows its text at once and the cover when it arrives.
- FatFs fast seek is turned on, because jumping backward in an 800 MB file otherwise
  re-reads the card's file table from the start. If the file is too fragmented for the
  table, ordinary seeking is used.

## Errors

| Situation | Behavior |
|---|---|
| Unreadable or protected file | Listed as such at import; the others continue |
| Conversion fails | Mark the book, keep it ticked, retry at the next launch |
| Not enough space | Refuse before changing the card, as for podcasts |
| `books.json` missing | Player shows no books; podcasts work |
| `books.json` damaged | Player says so under Books; podcasts work, and saved book places are kept |
| Chapters file missing or damaged | Play the book as one chapter |

## Testing

- `m4b`: tags and chapters like those of the seven real files, made with a generated tone; every
  series rule; no chapters, no cover, protected, damaged.
- `books`, `library`: duplicates, moved files, edits, migration of an existing database.
- `sync`: interruption after every step, companion files, low space, and proof that
  unrelated files and podcasts survive.
- Places: Mac to player and back, marks changed on either side, clearing, lost or damaged
  `progress.json` and `books.json`, a lost Mac database, a card with only books, and power
  loss at any write.
- Screens: each new one compared with an approved picture. Covers in the repository are made up,
  never real ones.
- On the player: cover and chapter reads, and 30 minutes of play with the cover on
  screen, without a gap in the sound; chapter jumps under 1 s in the longest book, and free memory.

Automated tests use no real books.

## Order of work

1. Mac: import, library and the Books tab.
2. Mac: conversion, card files and sync.
3. Player: reading books, places and chapters.
4. Player: screens and controls.
5. Tests on the real player with the user's books.

## Out of scope

Playback speed, bookmarks, sound bars for books, looking up details or covers online,
protected files, and books made of many audio files.

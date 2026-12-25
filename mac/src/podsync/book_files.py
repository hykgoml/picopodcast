"""Makes the three files the card holds for a book: its sound, chapters and cover."""

import json
import os
from collections.abc import Callable, Collection
from dataclasses import asdict
from pathlib import Path

from .audio import BYTES_PER_SECOND, AudioError, run
from .models import Book
from .naming import BOOK_ENDINGS

COVER = 136  # pixels each way
COVER_BYTES = COVER * COVER * 2
BACKGROUND = 0x040A0B  # the player's screen
PLAIN = (BACKGROUND >> 8 & 0xF800 | BACKGROUND >> 5 & 0x07E0 | BACKGROUND >> 3 & 0x001F).to_bytes(2, "little")
MOST_BYTES = 4_000_000_000  # FAT32 cannot hold more in one file
FFMPEG = ["ffmpeg", "-nostdin", "-v", "error", "-y", "-protocol_whitelist", "file"]


def cached(cache: Path, book_id: str) -> dict[str, Path]:
    return {ending: cache / "books" / f"{book_id}.{ending}" for ending in BOOK_ENDINGS}


def ready(cache: Path, book_id: str) -> bool:
    return all(path.exists() for path in cached(cache, book_id).values())


def make(book: Book, cache: Path, stopped: Callable[[], bool], report: Callable[[int], None]) -> None:
    """Convert a book, reporting percentages. Leaves either all three files or none."""
    source, targets = Path(book.file), cached(cache, book.id)
    if not source.is_file():
        raise AudioError("The original file has moved. Import it again.")
    if book.duration_s * BYTES_PER_SECOND > MOST_BYTES:
        raise AudioError("This book is too long for one file on the card")
    partial = {ending: path.with_name(path.name + ".converting") for ending, path in targets.items()}
    try:
        targets["mp3"].parent.mkdir(parents=True, exist_ok=True)
        _convert(book, source, partial["mp3"], stopped, report)
        partial["cover"].write_bytes(cover(source, partial["cover"], stopped))
        chapters = {"version": 1, "chapters": [asdict(c) for c in book.chapters]}
        partial["json"].write_text(json.dumps(chapters, ensure_ascii=False), encoding="utf-8")
        for ending, path in targets.items():
            os.replace(partial[ending], path)
    except OSError as error:
        raise AudioError(f"Could not save the book: {error.strerror}") from None
    finally:
        for path in partial.values():
            path.unlink(missing_ok=True)


def _convert(book: Book, source: Path, target: Path, stopped, report) -> None:
    command = [
        *FFMPEG, "-i", f"file:{source}", "-map", "0:a:0", "-vn", "-ac", "1", "-ar", "44100",
        "-c:a", "libmp3lame", "-b:a", "64k", "-map_metadata", "-1", "-map_chapters", "-1", "-id3v2_version", "3",
        "-metadata", f"title={book.title}", "-metadata", f"artist={book.author}",
        "-metadata", f"album={book.series or book.title}", "-f", "mp3", f"file:{target}",
    ]
    shown = -1

    def tick() -> None:
        nonlocal shown
        done = target.stat().st_size if target.exists() else 0
        percent = min(99, done * 100 // (book.duration_s * BYTES_PER_SECOND))
        if percent != shown:
            shown = percent
            report(percent)

    worked = run(command, stopped, 600 + book.duration_s / 60, tick)
    if not worked or not target.exists():
        raise AudioError("This book's sound could not be converted")
    seconds = target.stat().st_size / BYTES_PER_SECOND
    if abs(seconds - book.duration_s) > max(5, book.duration_s / 200):
        raise AudioError("The original file seems to be incomplete")


def cover(source: Path, scratch: Path, stopped: Callable[[], bool]) -> bytes:
    """The picture in the book or beside it as the screen's pixels, or plain background."""
    beside = [source.parent / name for name in ("cover.jpg", "cover.jpeg", "cover.png")]
    beside += [source.with_suffix(ending) for ending in (".jpg", ".jpeg", ".png")]
    size = f"{COVER}:{COVER}"
    shape = (f"scale={size}:force_original_aspect_ratio=decrease:flags=lanczos,"
             f"pad={size}:(ow-iw)/2:(oh-ih)/2:0x{BACKGROUND:06x}")
    for picture in [source, *(path for path in beside if path.is_file())]:
        worked = run([*FFMPEG, "-i", f"file:{picture}", "-map", "0:v:0", "-frames:v", "1", "-vf", shape,
                      "-pix_fmt", "rgb565le", "-f", "rawvideo", f"file:{scratch}"], stopped, 60)
        if worked and scratch.exists() and scratch.stat().st_size == COVER_BYTES:
            return scratch.read_bytes()
    return PLAIN * (COVER * COVER)


def tidy(cache: Path) -> None:
    """Delete what a conversion left if the app was killed."""
    for path in (cache / "books").glob("*.converting"):
        path.unlink(missing_ok=True)


def prune(cache: Path, wanted: Collection[str]) -> None:
    """Delete the files of books that are no longer wanted."""
    for ending in BOOK_ENDINGS:
        for path in (cache / "books").glob(f"*.{ending}"):
            if path.stem not in wanted:
                path.unlink(missing_ok=True)

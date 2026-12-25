"""Reads what an audiobook file says about itself."""

import json
import re
import subprocess
from pathlib import Path

from .feeds import clean
from .models import Book, Chapter
from .naming import book_id, book_stem

PART_MS = 30 * 60 * 1000  # for books without chapters
PROBE_TIMEOUT_S = 60
PROTECTED = {"aavd", "drms"}

_NUMBER = r"(\d+(?:\.\d+)?)"
_BOOK_N = re.compile(rf"^(.*?)[\s,:(–-]*\b(?:book|bk\.?|volume|vol\.?)\s*#?\s*{_NUMBER}\b", re.IGNORECASE)
_SORTED = re.compile(rf"^(.+?)[\s,]+{_NUMBER}\s+[-–:]\s+\S")
_UNABRIDGED = re.compile(r"\s*[(\[](?:un)?abridged[)\]]", re.IGNORECASE)


class BookError(Exception):
    pass


def read(path: Path) -> Book:
    """Everything the library needs to know about a file."""
    data = _probe(path)
    audio = next((s for s in data.get("streams", []) if s.get("codec_type") == "audio"), None)
    if audio and audio.get("codec_tag_string") in PROTECTED:
        raise BookError("protected, cannot be converted")
    try:
        duration = float(data["format"]["duration"])
    except (KeyError, ValueError):
        duration = 0
    if not audio or duration < 1:
        raise BookError("no audio found")
    tags = {k.lower(): clean(v, "") for k, v in data["format"].get("tags", {}).items()}
    tag = lambda *names: next((tags[n] for n in names if tags.get(n)), "")
    title = _UNABRIDGED.sub("", tag("title", "album")) or clean(path.stem, "Book")
    author = tag("album_artist", "artist")
    series, number = guess_series(tags, title, path.parent.name)
    id = book_id(title, author, int(duration))
    title = shorten_title(title, series, number)
    return Book(id, title, author, tag("composer"), series, number, str(path), book_stem(title, id),
                int(duration), _chapters(data.get("chapters", []), int(duration * 1000)))


def _probe(path: Path) -> dict:
    # The file is untrusted: never let it make ffprobe open a URL.
    command = ["ffprobe", "-v", "error", "-protocol_whitelist", "file", "-show_format", "-show_streams",
               "-show_chapters", "-of", "json", f"file:{path}"]
    try:
        result = subprocess.run(command, stdin=subprocess.DEVNULL, capture_output=True, timeout=PROBE_TIMEOUT_S)
        data = json.loads(result.stdout or b"{}")
    except FileNotFoundError:
        raise BookError("ffprobe is not installed") from None
    except (subprocess.TimeoutExpired, ValueError):
        raise BookError("could not be read") from None
    if result.returncode or "format" not in data:
        raise BookError("could not be read")
    return data


def _plain(number: str) -> str:
    whole, _, part = number.partition(".")
    part = part.rstrip("0")
    return (whole.lstrip("0") or "0") + (f".{part}" if part else "")


def guess_series(tags: dict[str, str], title: str, folder: str = "") -> tuple[str | None, str | None]:
    """The series and the book's number in it, as far as the tags tell. Tag names are in lower case."""
    series, number = tags.get("series") or None, None
    if found := re.search(_NUMBER, tags.get("part") or tags.get("series-part") or ""):
        number = found[1]
    guesses = []
    if found := _SORTED.match(tags.get("sort_album", "")):
        guesses.append(found.groups())
    for name in ("album", "subtitle", "title"):
        text = _UNABRIDGED.sub("", tags.get(name, ""))
        rest = text[len(title):]
        if text.startswith(title) and re.match(r"\s*[:(–-]", rest):
            text = rest.lstrip(" :(–-")
        if found := _BOOK_N.match(text):
            guess = found[1]
            if text == title:  # the book's own title comes first
                guess = re.split(r": | [(–-] ?", guess)[-1]
            guesses.append((guess.strip(" ,:(–-"), found[2]))
    for guess, n in guesses:
        if series is None and guess:
            series = guess
        if number is None and series and guess in ("", series):
            number = n
    if series is None:
        return None, None
    if number is None and (found := re.search(rf"\bbook\s+{_NUMBER}", folder, re.IGNORECASE)):
        number = found[1]
    return series, _plain(number) if number else None


def shorten_title(title: str, series: str | None, number: str | None) -> str:
    """Leave out the series and number, which are shown separately."""
    if not series or not number:
        return title
    place = rf"{re.escape(series)}[\s,:–-]*(?:book|bk\.?|volume|vol\.?)\s*#?\s*0*{re.escape(number)}"
    short = re.sub(rf"\s*[:,(–-]\s*{place}\)?$", "", title, flags=re.IGNORECASE)
    short = re.sub(rf"^{place}\s*[:–-]\s*", "", short, flags=re.IGNORECASE)
    return short.strip() or title


def _chapters(entries: list[dict], length_ms: int) -> tuple[Chapter, ...]:
    chapters = []
    for entry in sorted(entries, key=lambda e: float(e["start_time"])):
        start = round(float(entry["start_time"]) * 1000)
        if start >= length_ms or (chapters and start <= chapters[-1].start_ms):
            continue
        name = clean(entry.get("tags", {}).get("title"), "")
        chapters.append(Chapter(name if name and not name.isdigit() else f"Chapter {len(chapters) + 1}",
                                start if chapters else 0))
    return tuple(chapters) or tuple(Chapter(f"Part {n + 1}", n * PART_MS) for n in range(-(-length_ms // PART_MS)))

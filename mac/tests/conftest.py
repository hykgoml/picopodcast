import subprocess
import threading

import pytest

from podsync.feeds import Feed, FeedItem
from podsync.library import Library
from podsync.models import Book, Chapter
from podsync.naming import book_id, book_stem


@pytest.fixture
def stop():
    return threading.Event()


@pytest.fixture
def library():
    return Library(":memory:")


@pytest.fixture(scope="session")
def tone(tmp_path_factory):
    """Two seconds of stereo audio in a format the player does not use."""
    path = tmp_path_factory.mktemp("tone") / "tone.wav"
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "sine=frequency=440:duration=2",
                    "-ac", "2", "-ar", "48000", str(path)], check=True)
    return path.read_bytes()


@pytest.fixture
def make_book(tmp_path):
    """Makes short M4B files with the given tags, and chapters as (title, start in ms)."""
    def make(name, seconds=2, chapters=(), folder=None, **tags):
        path = (folder or tmp_path / "books") / name
        path.parent.mkdir(parents=True, exist_ok=True)
        quote = lambda text: "".join(f"\\{c}" if c in "=;#\\\n" else c for c in text)
        lines = [";FFMETADATA1", *(f"{k}={quote(v)}" for k, v in tags.items())]
        for i, (title, start) in enumerate(chapters):
            end = chapters[i + 1][1] if i + 1 < len(chapters) else seconds * 1000
            lines += ["[CHAPTER]", "TIMEBASE=1/1000", f"START={start}", f"END={end}", f"title={quote(title)}"]
        notes = tmp_path / "notes.txt"
        notes.write_text("\n".join(lines) + "\n")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"sine=duration={seconds}", "-i", str(notes),
                        "-map", "0:a", "-map_metadata", "1", "-map_chapters", "1", "-c:a", "aac",
                        "-movflags", "use_metadata_tags" if "SERIES" in tags else "0", "-f", "mp4", str(path)], check=True)
        return path
    return make


@pytest.fixture
def book():
    def make(title, series=None, number=None, seconds=3600):
        id = book_id(title, "A. Writer", seconds)
        return Book(id, title, "A. Writer", "B. Reader", series, number, f"/nowhere/{title}.m4b",
                    book_stem(title, id), seconds, (Chapter("Chapter 1", 0),))
    return make



def make_feed(title="Show", *names):
    return Feed(title, [FeedItem(n, f"Title {n}", f"https://x/{n}.mp3", "2026-01-01", i + 1)
                        for i, n in enumerate(names)])

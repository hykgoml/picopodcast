"""IDs and FAT32-safe names for everything stored on the card."""

import hashlib
import re
import unicodedata

MAX_TITLE = 80
_FORBIDDEN = re.compile(r'[<>:"/\\|?*\x00-\x1f\x7f]')
_MANAGED = re.compile(r"^.+ \[([0-9a-f]{8})\]\.mp3$")
BOOKS_FOLDER = "_books"  # stands for /Books in the paths this app records; see Card.file
BOOK_ENDINGS = ("mp3", "json", "cover")  # sound, chapters, picture
_MANAGED_BOOK = re.compile(rf"^.+ \[[0-9a-f]{{8}}\]\.({'|'.join(BOOK_ENDINGS)})$")


def _digest(text: str) -> str:
    return hashlib.sha256(text.encode()).hexdigest()[:16]


def show_id(feed_url: str) -> str:
    return _digest(feed_url)


def episode_id(feed_url: str, identity: str) -> str:
    return _digest(f"{feed_url}\n{identity}")


def safe_title(title: str, fallback: str) -> str:
    text = unicodedata.normalize("NFKD", title).encode("ascii", "ignore").decode()
    text = " ".join(_FORBIDDEN.sub(" ", text).split())
    return text.strip(". ")[:MAX_TITLE].strip(". ") or fallback


def episode_filename(published: str | None, title: str, id: str) -> str:
    prefix = f"{published} " if published else ""
    return f"{prefix}{safe_title(title, 'Episode')} [{id[:8]}].mp3"


def short_id(filename: str) -> str | None:
    """The short ID in a managed file name, or None if the app did not name it."""
    match = None if filename.startswith(".") else _MANAGED.match(filename)
    return match.group(1) if match else None


def managed(folder: str, filename: str) -> bool:
    """Whether this app could have put a file of this name in this folder of the card."""
    if folder.lower() != BOOKS_FOLDER:
        return short_id(filename) is not None
    return not filename.startswith(".") and _MANAGED_BOOK.match(filename) is not None


def book_paths(stem: str) -> dict[str, str]:
    """The path, as this app records it, of each of a book's files."""
    return {ending: f"{BOOKS_FOLDER}/{stem}.{ending}" for ending in BOOK_ENDINGS}


def book_id(title: str, author: str, seconds: int) -> str:
    return _digest(f"book\n{title}\n{author}\n{seconds}")


def book_stem(title: str, id: str) -> str:
    return f"{safe_title(title, 'Book')} [{id[:8]}]"

"""IDs and FAT32-safe names for everything stored on the card."""

import hashlib
import re
import unicodedata

MAX_TITLE = 80
_FORBIDDEN = re.compile(r'[<>:"/\\|?*\x00-\x1f\x7f]')
_MANAGED = re.compile(r"^.+ \[([0-9a-f]{8})\]\.mp3$")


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

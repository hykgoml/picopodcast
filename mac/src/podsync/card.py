"""The card layout shared with the player firmware."""

import json
import os
import shutil
import uuid
from dataclasses import dataclass
from pathlib import Path

from .feeds import clean
from .naming import BOOKS_FOLDER, managed

VERSION = 1


class CardError(Exception):
    pass


class _Unreadable(Exception):
    pass


@dataclass(frozen=True)
class Headphones:
    name: str
    working: bool  # whether the last connection attempt succeeded


@dataclass(frozen=True)
class PlayerStatus:
    """What the player last reported about itself."""
    headphones: list[Headphones]  # most recently used first
    handled: dict[str, int]  # the last request of each kind it acted on


def _whole(value) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


class Card:
    def __init__(self, root: Path):
        self.root = Path(root)
        self.base = self.root / "Podcasts"
        self.books = self.root / "Books"
        self._old_books = self.base / BOOKS_FOLDER  # where they were at first

    def file(self, path: str) -> Path:
        """Where a file is, given its path as this app records it: show/file or _books/file."""
        folder, _, name = path.partition("/")
        if folder.lower() != BOOKS_FOLDER:
            return self.base / path
        old = self._old_books / name
        return old if old.exists() and not (self.books / name).exists() else self.books / name

    def tidy_folders(self) -> None:
        """Give a card from an earlier version its present layout. Safe to interrupt."""
        if self.root.is_dir() and "podcasts" in os.listdir(self.root):
            os.rename(self.root / "podcasts", self.base)
        if self._old_books.is_dir() and not self._old_books.is_symlink():
            self.books.mkdir(exist_ok=True)
            for file in self._old_books.iterdir():
                if managed(BOOKS_FOLDER, file.name) and not (self.books / file.name).exists():
                    os.rename(file, self.books / file.name)
            try:
                self._old_books.rmdir()
            except OSError:
                pass  # something else is in there
        old = self.base / "books.json"
        if old.exists():
            if (self.books / "books.json").exists():
                old.unlink()
            else:
                self.books.mkdir(exist_ok=True)
                os.rename(old, self.books / "books.json")

    def _read(self, name: str, folder: Path | None = None) -> dict | None:
        """A contract file's contents, or None if absent."""
        try:
            data = json.loads(((folder or self.base) / name).read_bytes())
        except FileNotFoundError:
            return None
        except ValueError:
            raise _Unreadable from None
        except OSError as error:
            raise CardError(f"Could not read {name}: {error.strerror}") from None
        if not isinstance(data, dict) or not _whole(data.get("version")):
            raise _Unreadable
        if data["version"] != VERSION:
            raise CardError(f"{name} was written by a different version of this software")
        return data

    def _write(self, name: str, data: dict, folder: Path | None = None) -> None:
        folder = folder or self.base
        folder.mkdir(exist_ok=True)
        temporary = folder / f"{name}.tmp"
        with open(temporary, "w", encoding="utf-8") as file:
            json.dump(data, file, ensure_ascii=False, indent=1)
            file.flush()
            os.fsync(file.fileno())
        os.replace(temporary, folder / name)

    def device_id(self) -> str | None:
        try:
            data = self._read("device.json")
        except _Unreadable:
            raise CardError("device.json on this card is damaged") from None
        if data is None:
            return None
        if not isinstance(data.get("device_id"), str) or not data["device_id"]:
            raise CardError("device.json on this card is damaged")
        return data["device_id"]

    def set_up(self) -> str:
        """Return the card's device ID, creating one if it has none."""
        id = self.device_id()
        if id is None:
            id = str(uuid.uuid4())
            self._write("device.json", {"version": VERSION, "device_id": id, "name": "Podcast Player"})
        return id

    def progress(self, cleared: int = 0) -> tuple[list[tuple[str, int, bool]], str | None]:
        """Saved positions as (episode ID, seconds, finished), and a warning if unreadable.

        Positions from before the last "clear" request are ignored: the player
        has not acted on that request yet.
        """
        entries, warning = self._places("episodes", cleared)
        return [(id, e["position_s"], e["finished"]) for id, e in entries.items()], warning

    def book_places(self, cleared: int = 0) -> list[tuple[str, int, int, bool]]:
        """Saved places in books as (book ID, mark, seconds, finished)."""
        entries, _ = self._places("books", cleared)
        return [(id, e["mark"], e["position_s"], e["finished"]) for id, e in entries.items()
                if _whole(e.get("mark")) and 0 <= e["mark"] < 2**31]

    def _places(self, kind: str, cleared: int) -> tuple[dict[str, dict], str | None]:
        damaged = "The player's saved positions are damaged and were ignored"
        try:
            data = self._read("progress.json")
            if data is None:  # the player may have lost power just before renaming this
                try:
                    data = self._read("progress.new")
                except _Unreadable:
                    pass
        except _Unreadable:
            return {}, damaged
        if data and data.get("cleared", 0) != cleared:
            return {}, None
        entries = (data or {}).get(kind, {})
        if not isinstance(entries, dict):
            return {}, damaged
        return {id: entry for id, entry in entries.items()
                if isinstance(entry, dict) and _whole(entry.get("position_s"))
                and 0 <= entry["position_s"] < 2**31 and isinstance(entry.get("finished"), bool)}, None

    def check_library(self) -> None:
        """Refuse to replace a library.json or books.json from a different version."""
        for name, folder in (("library.json", self.base), ("books.json", self.books), ("books.json", self.base)):
            try:
                self._read(name, folder)
            except _Unreadable:
                pass  # damaged: the next write rebuilds it

    def write_library(self, shows: list[dict]) -> None:
        self._write("library.json", {"version": VERSION, "shows": shows})

    def write_books(self, books: list[dict], cleared: int) -> None:
        if books or (self.books / "books.json").exists():
            self._write("books.json", {"version": VERSION, "cleared": cleared, "books": books}, self.books)

    def settings(self) -> dict | None:
        """What settings.json holds, or None if it is absent or damaged."""
        try:
            return self._read("settings.json")
        except _Unreadable:
            return None

    def status(self) -> PlayerStatus | None:
        """The player's own report, or None if it has not made one."""
        try:
            data = self._read("player.json")
        except _Unreadable:
            return None
        if data is None:
            return None
        paired, handled = data.get("headphones"), data.get("handled")
        return PlayerStatus(
            [Headphones(clean(h["name"], "Unnamed")[:60], h.get("working") is True)
             for h in (paired if isinstance(paired, list) else [])
             if isinstance(h, dict) and isinstance(h.get("name"), str)],
            {k: v for k, v in (handled if isinstance(handled, dict) else {}).items() if _whole(v)})

    def write_settings(self, payload: dict) -> None:
        self.settings()  # refuses to replace a newer version
        self._write("settings.json", {"version": VERSION, **payload})

    def size(self, path: str) -> int | None:
        """Size of a file given its path as this app records it, or None if absent."""
        file = self.file(path)
        return file.stat().st_size if file.is_file() and not file.is_symlink() else None

    def _managed(self, suffix: str) -> list[Path]:
        """Files in show folders and /Books whose names, without suffix, look like this app's."""
        folders = [(folder, folder.name) for folder in self.base.iterdir()] if self.base.is_dir() else []
        return [file for folder, name in [*folders, (self.books, BOOKS_FOLDER)]
                if folder.is_dir() and not folder.is_symlink()
                for file in folder.iterdir()
                if file.name.endswith(suffix) and managed(name, file.name.removesuffix(suffix))
                and file.is_file() and not file.is_symlink()]

    def scan(self) -> dict[str, int]:
        return {f"{BOOKS_FOLDER if f.parent == self.books else f.parent.name}/{f.name}": f.stat().st_size
                for f in self._managed("")}

    def partials(self) -> list[Path]:
        return self._managed(".part")

    def free(self) -> int:
        return shutil.disk_usage(self.root).free

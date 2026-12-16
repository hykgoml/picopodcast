"""The card layout shared with the player firmware."""

import json
import os
import shutil
import uuid
from dataclasses import dataclass
from pathlib import Path

from .feeds import clean
from .naming import short_id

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
        self.base = self.root / "podcasts"

    def _read(self, name: str) -> dict | None:
        """A contract file's contents, or None if absent."""
        try:
            data = json.loads((self.base / name).read_bytes())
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

    def _write(self, name: str, data: dict) -> None:
        self.base.mkdir(exist_ok=True)
        temporary = self.base / f"{name}.tmp"
        with open(temporary, "w", encoding="utf-8") as file:
            json.dump(data, file, ensure_ascii=False, indent=1)
            file.flush()
            os.fsync(file.fileno())
        os.replace(temporary, self.base / name)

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
        try:
            data = self._read("progress.json")
            if data is None:  # the player may have lost power just before renaming this
                try:
                    data = self._read("progress.new")
                except _Unreadable:
                    pass
        except _Unreadable:
            return [], "The player's saved positions are damaged and were ignored"
        if data and data.get("cleared", 0) != cleared:
            return [], None
        entries = (data or {}).get("episodes", {})
        if not isinstance(entries, dict):
            return [], "The player's saved positions are damaged and were ignored"
        found = []
        for id, entry in entries.items():
            if isinstance(entry, dict) and _whole(entry.get("position_s")) \
                    and 0 <= entry["position_s"] < 2**31 and isinstance(entry.get("finished"), bool):
                found.append((id, entry["position_s"], entry["finished"]))
        return found, None

    def check_library(self) -> None:
        """Refuse to replace a library.json from a different version."""
        try:
            self._read("library.json")
        except _Unreadable:
            pass  # damaged: the next write rebuilds it

    def write_library(self, shows: list[dict]) -> None:
        self._write("library.json", {"version": VERSION, "shows": shows})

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
        """Size of a file given its path relative to /podcasts, or None if absent."""
        file = self.base / path
        return file.stat().st_size if file.is_file() and not file.is_symlink() else None

    def _managed(self, suffix: str) -> list[Path]:
        """Files one folder deep whose names, without suffix, look like this app's."""
        if not self.base.is_dir():
            return []
        return [file for folder in self.base.iterdir() if folder.is_dir() and not folder.is_symlink()
                for file in folder.iterdir()
                if file.name.endswith(suffix) and short_id(file.name.removesuffix(suffix))
                and file.is_file() and not file.is_symlink()]

    def scan(self) -> dict[str, int]:
        return {f"{f.parent.name}/{f.name}": f.stat().st_size for f in self._managed("")}

    def partials(self) -> list[Path]:
        return self._managed(".part")

    def free(self) -> int:
        return shutil.disk_usage(self.root).free

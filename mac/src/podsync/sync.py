"""Works out what to change on the card, then changes it.

Only files recorded in the library as copied to or adopted from this device are
ever deleted or replaced. Each copy is recorded before it starts, so a sync that
is interrupted at any point is finished or cleaned up by the next one.
"""

import os
import threading
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

from .audio import BYTES_PER_SECOND, Stopped, cached_path
from .card import Card
from .library import Library
from .models import Episode, Show
from .naming import short_id

RESERVE = 50 * 1024 * 1024
_CHUNK = 1024 * 1024


class SyncError(Exception):
    pass


@dataclass(frozen=True)
class Entry:
    show: Show
    episode: Episode
    path: str  # relative to /podcasts
    size: int
    source: Path | None = None  # set when the file must be copied


@dataclass
class Plan:
    device_id: str
    free: int
    keep: list[Entry] = field(default_factory=list)
    add: list[Entry] = field(default_factory=list)
    remove: dict[str, int] = field(default_factory=dict)  # path -> size
    failed: list[tuple[Episode, str]] = field(default_factory=list)

    @property
    def shortfall(self) -> int:
        """Bytes missing before this plan would fit, or 0."""
        if not self.add:
            return 0
        needed = sum(e.size for e in self.add) + RESERVE
        return max(0, needed - self.free - sum(self.remove.values()))


def _key(path: str) -> tuple[str, str | None]:
    folder, _, name = path.partition("/")
    return folder.lower(), short_id(name)


def _check_connected(card: Card, device_id: str) -> None:
    """Stop if the card was unplugged, or swapped for another one."""
    if card.device_id() != device_id:
        raise SyncError("The player was disconnected. Reconnect it and sync again.")


def on_player(paths, episodes: list[tuple[Show, Episode]]) -> set[str]:
    """IDs of the episodes that the given card paths belong to."""
    keys = {_key(path) for path in paths}
    return {e.id for show, e in episodes if (show.folder.lower(), e.id[:8]) in keys}


def build_plan(library: Library, card: Card, device_id: str, desired: list[tuple[Show, Episode]],
               cache: Path, errors: dict[str, str]) -> Plan:
    try:
        card.check_library()
        plan = Plan(device_id, card.free())
        recorded = library.copies(device_id)
        on_card = {path: size for path in recorded if (size := card.size(path)) is not None}
        owned = {path.lower() for path in recorded}
        intact = {_key(path): path for path, size in on_card.items() if size == recorded[path]}
        kept = set()
        for show, episode in desired:
            path = intact.get((show.folder.lower(), episode.id[:8]))
            if path:
                kept.add(path)
                plan.keep.append(Entry(show, episode, path, on_card[path]))
                continue
            path = f"{show.folder}/{episode.filename}"
            source = cached_path(cache, episode.id)
            if not source.exists():
                plan.failed.append((episode, errors.get(episode.id, "Not downloaded")))
            elif path.lower() not in owned and (card.base / path).exists():
                plan.failed.append((episode, "Another file on the card has the same name"))
            else:
                plan.add.append(Entry(show, episode, path, source.stat().st_size, source))
        plan.remove = {path: size for path, size in on_card.items() if path not in kept}
        _check_connected(card, device_id)  # or files would only seem to be missing
        return plan
    except OSError as error:
        raise SyncError(f"Could not read the player: {error.strerror}") from None


def apply_plan(library: Library, card: Card, plan: Plan, stop: threading.Event,
               report: Callable[[str], None] = lambda text: None) -> None:
    if plan.shortfall:
        raise SyncError("Not enough space on the card")
    try:
        _check_connected(card, plan.device_id)
        for partial in card.partials():
            partial.unlink()
        # Records of files that are already gone must not claim a later file of that name.
        for path in library.copies(plan.device_id).keys() - {e.path for e in plan.keep} - plan.remove.keys():
            library.forget_copy(plan.device_id, path)
        card.write_library(_manifest(plan.keep))
        for path in plan.remove:
            report(f"Removing {path.partition('/')[2]}")
            file = card.base / path
            file.unlink(missing_ok=True)
            _check_connected(card, plan.device_id)  # "missing" may mean unplugged
            library.forget_copy(plan.device_id, path)
            try:
                file.parent.rmdir()
            except OSError:
                pass  # not empty
        for number, entry in enumerate(plan.add, 1):
            report(f"Copying {number} of {len(plan.add)}: {entry.episode.title}")
            _check_connected(card, plan.device_id)
            owned = {path.lower() for path in library.copies(plan.device_id)}
            if entry.path.lower() not in owned and (card.base / entry.path).exists():
                raise SyncError(f"Another file on the card is already named {entry.path}")
            library.record_copy(plan.device_id, entry.path, entry.size, complete=False)
            _copy(entry.source, card.base / entry.path, entry.size, stop)
            library.record_copy(plan.device_id, entry.path, entry.size)
        _check_connected(card, plan.device_id)
        card.write_library(_manifest(plan.keep + plan.add))
        for entry in plan.keep:  # a copy interrupted just after finishing is now known good
            library.record_copy(plan.device_id, entry.path, entry.size)
    except OSError as error:
        raise SyncError(f"The sync was interrupted ({error.strerror}). "
                        "Reconnect the player and sync again.") from None


def _copy(source: Path, target: Path, size: int, stop: threading.Event) -> None:
    target.parent.mkdir(exist_ok=True)
    partial = target.with_name(target.name + ".part")
    with open(source, "rb") as reader, open(partial, "wb") as writer:
        while chunk := reader.read(_CHUNK):
            if stop.is_set():
                raise Stopped
            writer.write(chunk)
        writer.flush()
        os.fsync(writer.fileno())
    if partial.stat().st_size != size:
        raise SyncError("A copied file did not match the original. Sync again.")
    os.replace(partial, target)


def _manifest(entries: list[Entry]) -> list[dict]:
    shows: dict[str, tuple[Show, list[Entry]]] = {}
    for entry in entries:
        shows.setdefault(entry.show.id, (entry.show, []))[1].append(entry)
    return [{
        "id": show.id,
        "title": show.title,
        "episodes": [{
            "id": e.episode.id,
            "title": e.episode.title,
            "path": e.path,
            "published": e.episode.published,
            "duration_s": round(e.size / BYTES_PER_SECOND),
            "size_bytes": e.size,
            "pinned": e.episode.pinned,
        } for e in sorted(group, key=lambda e: -e.episode.sort_key)],
    } for show, group in sorted(shows.values(), key=lambda s: (s[0].title.lower(), s[0].id))]

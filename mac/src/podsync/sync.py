"""Works out what to change on the card, then changes it.

Only files recorded in the library as copied to or adopted from this device are
ever deleted or replaced. Each copy is recorded before it starts, so a sync that
is interrupted at any point is finished or cleaned up by the next one.
"""

import os
import threading
import time
from collections.abc import Callable, Sequence
from dataclasses import dataclass, field
from pathlib import Path

from . import book_files, books
from .audio import BYTES_PER_SECOND, Stopped, cached_path
from .banner import Step
from .card import Card
from .library import Library
from .models import Book, Episode, Show
from .naming import book_paths, short_id

RESERVE = 50 * 1024 * 1024
_CHUNK = 1024 * 1024
_STORE_EVERY = 8 * _CHUNK  # or macOS keeps most of a file in memory, and progress means little


class SyncError(Exception):
    pass


@dataclass(frozen=True)
class Entry:
    show: Show
    episode: Episode
    path: str  # relative to /podcasts
    size: int
    source: Path | None = None  # set when the file must be copied


@dataclass(frozen=True)
class BookEntry:
    book: Book
    files: dict[str, int]  # path -> size
    sources: dict[str, Path] = field(default_factory=dict)  # path -> what to copy there

    @property
    def to_copy(self) -> int:
        return sum(self.files[path] for path in self.sources)


@dataclass
class Plan:
    device_id: str
    free: int
    keep: list[Entry] = field(default_factory=list)
    add: list[Entry] = field(default_factory=list)
    remove: dict[str, int] = field(default_factory=dict)  # path -> size
    failed: list[tuple[Episode, str]] = field(default_factory=list)
    keep_books: list[BookEntry] = field(default_factory=list)
    add_books: list[BookEntry] = field(default_factory=list)
    late_books: list[tuple[Book, str]] = field(default_factory=list)  # wanted, but cannot be copied yet

    @property
    def shortfall(self) -> int:
        """Bytes missing before this plan would fit, or 0."""
        if not self.add and not self.add_books:
            return 0
        needed = sum(e.size for e in self.add) + sum(e.to_copy for e in self.add_books) + RESERVE
        return max(0, needed - self.free - sum(self.remove.values()))


def key(path: str) -> tuple[str, str | None]:
    folder, _, name = path.partition("/")
    return folder.lower(), short_id(name)


def _check_connected(card: Card, device_id: str) -> None:
    """Stop if the card was unplugged, or swapped for another one."""
    if card.device_id() != device_id:
        raise SyncError("The player was disconnected. Reconnect it and sync again.")


def on_player(paths, episodes: list[tuple[Show, Episode]]) -> set[str]:
    """IDs of the episodes that the given card paths belong to."""
    keys = {key(path) for path in paths}
    return {e.id for show, e in episodes if (show.folder.lower(), e.id[:8]) in keys}


def build_plan(library: Library, card: Card, device_id: str, desired: list[tuple[Show, Episode]],
               cache: Path, errors: dict[str, str], wanted_books: Sequence[Book] = ()) -> Plan:
    try:
        card.check_library()
        # Part copies left by an interrupted sync are deleted before anything is copied
        plan = Plan(device_id, card.free() + sum(path.stat().st_size for path in card.partials()))
        recorded = library.copies(device_id)
        on_card = {path: size for path in recorded if (size := card.size(path)) is not None}
        owned = {path.lower() for path in recorded}
        intact = {key(path): path for path, size in on_card.items() if size == recorded[path]}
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
            elif path.lower() not in owned and card.file(path).exists():
                plan.failed.append((episode, "Another file on the card has the same name"))
            else:
                plan.add.append(Entry(show, episode, path, source.stat().st_size, source))
        for book in wanted_books:
            kept |= _plan_book(plan, card, book, cache, recorded, on_card, owned)
        plan.remove = {path: size for path, size in on_card.items() if path not in kept}
        _check_connected(card, device_id)  # or files would only seem to be missing
        return plan
    except OSError as error:
        raise SyncError(f"Could not read the player: {error.strerror}") from None


def _plan_book(plan: Plan, card: Card, book: Book, cache: Path, recorded: dict[str, int],
               on_card: dict[str, int], owned: set[str]) -> set[str]:
    """Add one book to the plan. Returns its files that are already on the card and intact."""
    intact = {path.lower(): path for path, size in on_card.items() if size == recorded[path]}
    cached = book_files.cached(cache, book.id)
    files, sources, problem = {}, {}, None
    for ending, path in book_paths(book.stem).items():
        if path.lower() in intact:
            path = intact[path.lower()]
            files[path] = on_card[path]
        elif not cached[ending].exists():
            problem = problem or book.error or "Still being converted"
        elif path.lower() not in owned and card.file(path).exists():
            problem = "Another file on the card has the same name"
        else:
            files[path], sources[path] = cached[ending].stat().st_size, cached[ending]
    if problem:
        plan.late_books.append((book, problem))
    else:
        (plan.add_books if sources else plan.keep_books).append(BookEntry(book, files, sources))
    return files.keys() - sources.keys()


def apply_plan(library: Library, card: Card, plan: Plan, stop: threading.Event,
               report: Callable[[str], None] = lambda text: None, cleared: int = 0) -> None:
    if plan.shortfall:
        raise SyncError("Not enough space on the card")
    try:
        _check_connected(card, plan.device_id)
        for partial in card.partials():
            partial.unlink()
        card.tidy_folders()
        # Records of files that are already gone must not claim a later file of that name.
        present = {path for path in library.copies(plan.device_id) if card.size(path) is not None}
        _check_connected(card, plan.device_id)  # or files would only seem to be missing
        for path in library.copies(plan.device_id).keys() - present:
            library.forget_copy(plan.device_id, path)
        card.write_library(_manifest(plan.keep))
        card.write_books(_book_manifest(library, plan.keep_books), cleared)
        for path in plan.remove:
            report(Step(path.partition("/")[2], "Removing old files", 0, 0))
            file = card.file(path)
            file.unlink(missing_ok=True)
            _check_connected(card, plan.device_id)  # "missing" may mean unplugged
            library.forget_copy(plan.device_id, path)
            try:
                file.parent.rmdir()
            except OSError:
                pass  # not empty

        total = sum(e.size for e in plan.add) + sum(e.to_copy for e in plan.add_books)
        copied = 0

        def put(source: Path, path: str, size: int, label: str) -> None:
            nonlocal copied

            def say(done: int) -> None:
                report(Step(label, "Copying to the player", copied + done, total, in_bytes=True))
            say(0)
            _check_connected(card, plan.device_id)
            owned = {path.lower() for path in library.copies(plan.device_id)}
            if path.lower() not in owned and card.file(path).exists():
                raise SyncError(f"Another file on the card is already named {path}")
            library.record_copy(plan.device_id, path, size, complete=False)
            _copy(source, card.file(path), size, stop, say)
            library.record_copy(plan.device_id, path, size)
            copied += size

        for number, entry in enumerate(plan.add, 1):
            put(entry.source, entry.path, entry.size, f"Episode {number} of {len(plan.add)}: {entry.episode.title}")
        for number, entry in enumerate(plan.add_books, 1):
            for path, source in entry.sources.items():
                put(source, path, entry.files[path],
                    f"Book {number} of {len(plan.add_books)}: {entry.book.title}")
        _check_connected(card, plan.device_id)
        card.write_library(_manifest(plan.keep + plan.add))
        card.write_books(_book_manifest(library, plan.keep_books + plan.add_books), cleared)
        for entry in plan.keep:  # a copy interrupted just after finishing is now known good
            library.record_copy(plan.device_id, entry.path, entry.size)
        for entry in plan.keep_books + plan.add_books:
            for path, size in entry.files.items():
                library.record_copy(plan.device_id, path, size)
    except OSError as error:
        raise SyncError(f"The sync was interrupted ({error.strerror}). "
                        "Reconnect the player and sync again.") from None


def _copy(source: Path, target: Path, size: int, stop: threading.Event, report: Callable[[int], None]) -> None:
    target.parent.mkdir(exist_ok=True)
    partial = target.with_name(target.name + ".part")
    done, stored, shown = 0, 0, time.monotonic()
    with open(source, "rb") as reader, open(partial, "wb") as writer:
        while chunk := reader.read(_CHUNK):
            if stop.is_set():
                raise Stopped
            writer.write(chunk)
            done += len(chunk)
            if done - stored >= _STORE_EVERY:
                writer.flush()
                os.fsync(writer.fileno())
                stored = done
            if time.monotonic() - shown > 0.3:
                shown = time.monotonic()
                report(done)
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


def _book_manifest(library: Library, entries: list[BookEntry]) -> list[dict]:
    # Read again, for the latest places
    found = [(book, e.files) for e in entries if (book := library.book(e.book.id))]
    return [{
        "id": book.id,
        "title": book.title,
        "author": book.author,
        "series": book.series,
        "number": book.number,
        "path": next(p for p in files if p.endswith(".mp3")).removesuffix(".mp3").partition("/")[2],
        "duration_s": round(next(size for p, size in files.items() if p.endswith(".mp3")) / BYTES_PER_SECOND),
        "size_bytes": next(size for p, size in files.items() if p.endswith(".mp3")),
        "mark": book.mark,
        "position_s": book.position_s,
        "finished": book.finished,
    } for book, files in sorted(found, key=lambda item: books.order(item[0]))]

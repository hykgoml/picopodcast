"""Finds audiobooks on the Mac and puts them in order."""

import os
import threading
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
from pathlib import Path

from . import m4b
from .audio import Stopped
from .library import Library
from .m4b import BookError
from .models import Book

READERS = 4


@dataclass
class Found:
    new: list[Book] = field(default_factory=list)
    known: int = 0  # books already in the library
    copies: int = 0  # further files holding a book already counted
    unreadable: list[tuple[str, str]] = field(default_factory=list)  # file name, reason


def files(path: Path) -> list[Path]:
    """The M4B files at a path, at any depth. Hidden files and links are left out."""
    if path.is_file():
        if path.suffix.lower() != ".m4b":
            raise BookError("Only .m4b files can be imported")
        return [path]

    def refuse(error: OSError) -> None:
        if Path(error.filename) == path:
            raise BookError(f"Could not read that folder: {error.strerror}")

    found = []
    for folder, folders, names in os.walk(path, onerror=refuse):
        folders[:] = sorted(f for f in folders if not f.startswith("."))
        found += [Path(folder, n) for n in sorted(names) if n.lower().endswith(".m4b") and not n.startswith(".")]
    return [file for file in found if file.is_file() and not file.is_symlink()]


def find(path: Path, library: Library, stop: threading.Event, report: Callable[[str], None]) -> Found:
    """Read every book at a path. Known books whose file was moved are updated at once."""
    paths = files(path)
    result, seen = Found(), set()

    def read(file: Path) -> Book | str:
        if stop.is_set():
            return ""
        try:
            return m4b.read(file)
        except BookError as error:
            return str(error)

    with ThreadPoolExecutor(READERS) as pool:
        for number, (file, book) in enumerate(zip(paths, pool.map(read, paths)), 1):
            if stop.is_set():
                raise Stopped
            report(f"Reading {number} of {len(paths)}: {file.name}")
            if isinstance(book, str):
                result.unreadable.append((file.name, book))
            elif book.id in seen:
                result.copies += 1
            else:
                seen.add(book.id)
                if library.book(book.id):
                    library.add_book(book)
                    result.known += 1
                else:
                    result.new.append(book)
    result.new.sort(key=order)
    return result


def order(book: Book) -> tuple:
    """Series and single books together by name, and a series by number."""
    return ((book.series or book.title).casefold(), book.series is None,
            float(book.number) if book.number else float("inf"), book.title.casefold(), book.id)


def series_names(books: list[Book]) -> list[str]:
    """Each series once, in order, spelled as in its first book."""
    names: dict[str, str] = {}
    for book in sorted(books, key=order):
        if book.series:
            names.setdefault(book.series.casefold(), book.series)
    return list(names.values())


def in_series(books: list[Book], series: str) -> list[Book]:
    return [b for b in books if b.series and b.series.casefold() == series.casefold()]

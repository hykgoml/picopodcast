"""Converts wanted books in the background, a few at a time."""

import threading
from pathlib import Path

from . import book_files, books
from .audio import AudioError, Stopped
from .library import Library
from .models import Book
from .naming import book_paths

AT_ONCE = 2


class Converter:
    def __init__(self, library: Library, cache: Path, stop: threading.Event):
        self._library, self._cache, self._stop = library, cache, stop
        self._lock = threading.Lock()
        self._threads: list[threading.Thread] = []
        self._percent: dict[str, int] = {}  # books being converted
        self._done: set[str] = set()  # finished or failed, and not yet reported
        self._failed: set[str] = set()  # not tried again until the error is cleared or the app restarts
        self._absent: set[str] = set()  # found to be missing from the connected player
        book_files.tidy(cache)

    def progress(self) -> dict[str, int]:
        with self._lock:
            return dict(self._percent)

    def remaining(self) -> int:
        """How many books are being converted or waiting for it."""
        with self._lock:
            return len(self._percent) + len(self._waiting())

    def take_done(self) -> set[str]:
        """IDs of books that finished or failed since this was last asked."""
        with self._lock:
            done, self._done = self._done, set()
            return done

    def missing_from_player(self, ids: set[str]) -> None:
        """Convert these even if some other player has them."""
        with self._lock:
            self._absent |= ids
        self.wake()

    def wake(self) -> None:
        """Start on any books that need converting."""
        with self._lock:
            self._threads = [t for t in self._threads if t.is_alive()]
            free = AT_ONCE - len(self._threads)
            for _ in range(min(free, len(self._waiting()))):
                thread = threading.Thread(target=self._work, name="convert")
                self._threads.append(thread)
                thread.start()

    def finish(self) -> None:
        """Wait for the threads to notice that the app is stopping."""
        with self._lock:
            threads = list(self._threads)
        for thread in threads:
            thread.join(5)

    def _waiting(self) -> list[Book]:
        copied = {path.lower() for path in self._library.copied_paths()}

        def needed(book: Book) -> bool:
            if not book.wanted or book.id in self._percent or (book.id in self._failed and book.error):
                return False
            if book_files.ready(self._cache, book.id):
                return False
            return book.id in self._absent or any(p.lower() not in copied for p in book_paths(book.stem).values())
        return sorted(filter(needed, self._library.books()), key=books.order)

    def _work(self) -> None:
        while True:
            with self._lock:
                waiting = [] if self._stop.is_set() else self._waiting()
                if not waiting:
                    # Leave the list now, so that wake() does not count on this thread
                    self._threads.remove(threading.current_thread())
                    return
                book = waiting[0]
                self._percent[book.id] = 0
            try:
                self._convert(book)
            finally:
                with self._lock:
                    del self._percent[book.id]

    def _convert(self, book: Book) -> None:
        def stopped() -> bool:
            now = self._library.book(book.id)
            return self._stop.is_set() or now is None or not now.wanted

        def report(percent: int) -> None:
            with self._lock:
                self._percent[book.id] = percent

        error = None
        try:
            book_files.make(book, self._cache, stopped, report)
        except Stopped:
            return
        except AudioError as caught:
            error = str(caught)
        except Exception as caught:  # a thread must not die silently
            error = f"Unexpected problem: {type(caught).__name__}"
        self._library.set_book_error(book.id, error)
        with self._lock:
            self._done.add(book.id)
            if error:
                self._failed.add(book.id)

"""Local storage for subscriptions, books, listening state and records of copied files."""

import json
import sqlite3
import threading
from collections.abc import Iterable
from dataclasses import asdict
from pathlib import Path

from .feeds import Feed
from .models import Book, Chapter, Episode, Show
from .naming import BOOKS_FOLDER, episode_filename, episode_id, safe_title, show_id

MAX_KEEP = 50

_SCHEMA = """
CREATE TABLE IF NOT EXISTS shows (
    id TEXT PRIMARY KEY, feed_url TEXT NOT NULL, title TEXT NOT NULL,
    folder TEXT NOT NULL UNIQUE COLLATE NOCASE, keep INTEGER NOT NULL DEFAULT 3,
    enabled INTEGER NOT NULL DEFAULT 1,
    etag TEXT, modified TEXT, error TEXT);
CREATE TABLE IF NOT EXISTS episodes (
    id TEXT PRIMARY KEY, show_id TEXT NOT NULL REFERENCES shows(id) ON DELETE CASCADE,
    title TEXT NOT NULL, url TEXT NOT NULL, filename TEXT NOT NULL, published TEXT,
    sort_key INTEGER NOT NULL DEFAULT 0, duration_s INTEGER,
    pinned INTEGER NOT NULL DEFAULT 0, added INTEGER NOT NULL DEFAULT 0, skipped INTEGER NOT NULL DEFAULT 0,
    finished INTEGER NOT NULL DEFAULT 0, position_s INTEGER NOT NULL DEFAULT 0, error TEXT);
CREATE INDEX IF NOT EXISTS episodes_by_show ON episodes(show_id, sort_key DESC);
CREATE TABLE IF NOT EXISTS books (
    id TEXT PRIMARY KEY, title TEXT NOT NULL, author TEXT NOT NULL, narrator TEXT NOT NULL,
    series TEXT, number TEXT, file TEXT NOT NULL, stem TEXT NOT NULL, duration_s INTEGER NOT NULL,
    chapters TEXT NOT NULL, wanted INTEGER NOT NULL DEFAULT 0, finished INTEGER NOT NULL DEFAULT 0,
    position_s INTEGER NOT NULL DEFAULT 0, mark INTEGER NOT NULL DEFAULT 0, error TEXT);
CREATE TABLE IF NOT EXISTS other_places (  -- in books that are not in the library
    id TEXT PRIMARY KEY, mark INTEGER NOT NULL, position_s INTEGER NOT NULL, finished INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS devices (id TEXT PRIMARY KEY);
CREATE TABLE IF NOT EXISTS copies (
    device_id TEXT NOT NULL, path TEXT NOT NULL COLLATE NOCASE, size INTEGER NOT NULL,
    complete INTEGER NOT NULL, PRIMARY KEY (device_id, path));
CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
"""


class Library:
    """Safe to use from several threads: one connection guarded by a lock."""

    def __init__(self, path: Path | str):
        if path != ":memory:":
            Path(path).parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        self._db = sqlite3.connect(path, check_same_thread=False)
        self._db.row_factory = sqlite3.Row
        self._db.execute("PRAGMA foreign_keys = ON")
        self._migrate()
        self._lock = threading.RLock()

    def _migrate(self) -> None:
        version = self._db.execute("PRAGMA user_version").fetchone()[0]
        old = self._db.execute("SELECT 1 FROM sqlite_master WHERE name = 'copies'").fetchone()
        if version < 1 and old:  # paths used to be case-sensitive, unlike the card
            with self._db:
                self._db.execute("ALTER TABLE copies RENAME TO old_copies")
        for table, column in (("shows", "enabled INTEGER NOT NULL DEFAULT 1"),
                              ("episodes", "added INTEGER NOT NULL DEFAULT 0")):
            columns = {row["name"] for row in self._db.execute(f"PRAGMA table_info({table})")}
            if columns and column.split()[0] not in columns:
                self._db.execute(f"ALTER TABLE {table} ADD COLUMN {column}")
        self._db.executescript(_SCHEMA)
        if version < 1:
            with self._db:
                if old:
                    self._db.execute("INSERT OR IGNORE INTO copies SELECT device_id, path, size, 1 FROM old_copies")
                    self._db.execute("DROP TABLE old_copies")
        self._db.execute("PRAGMA user_version = 2")

    def close(self) -> None:
        with self._lock:
            self._db.close()

    def _run(self, sql: str, args: tuple = ()) -> list[sqlite3.Row]:
        with self._lock, self._db:
            return self._db.execute(sql, args).fetchall()

    # Shows

    def shows(self) -> list[Show]:
        rows = self._run("SELECT * FROM shows ORDER BY title COLLATE NOCASE, id")
        return [_show(row) for row in rows]

    def show(self, id: str) -> Show | None:
        rows = self._run("SELECT * FROM shows WHERE id = ?", (id,))
        return _show(rows[0]) if rows else None

    def save_feed(self, feed_url: str, feed: Feed) -> Show:
        """Subscribe to a feed, or update it if already subscribed."""
        id = show_id(feed_url)
        with self._lock, self._db:
            if self.show(id) is None:
                folder = safe_title(feed.title, "Show")
                if folder.lower() == BOOKS_FOLDER or self._db.execute(
                        "SELECT 1 FROM shows WHERE folder = ?", (folder,)).fetchone():
                    folder = f"{folder} [{id[:8]}]"
                self._db.execute(
                    "INSERT INTO shows (id, feed_url, title, folder) VALUES (?, ?, ?, ?)",
                    (id, feed_url, feed.title, folder))
            self._db.execute(
                "UPDATE shows SET title = ?, etag = ?, modified = ?, error = NULL WHERE id = ?",
                (feed.title, feed.etag, feed.modified, id))
            for item in feed.items:
                eid = episode_id(feed_url, item.identity)
                self._db.execute(
                    """INSERT INTO episodes
                       (id, show_id, title, url, filename, published, sort_key, duration_s)
                       VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                       ON CONFLICT(id) DO UPDATE SET title = excluded.title, url = excluded.url,
                       published = excluded.published, sort_key = excluded.sort_key,
                       duration_s = excluded.duration_s""",
                    (eid, id, item.title, item.url,
                     episode_filename(item.published, item.title, eid),
                     item.published, item.sort_key, item.duration_s))
            return self.show(id)

    def set_show_error(self, id: str, error: str | None) -> None:
        self._run("UPDATE shows SET error = ? WHERE id = ?", (error, id))

    def change_keep(self, id: str, delta: int) -> None:
        self._run("UPDATE shows SET keep = MAX(0, MIN(?, keep + ?)) WHERE id = ?",
                  (MAX_KEEP, delta, id))

    def toggle_show(self, id: str) -> None:
        self._run("UPDATE shows SET enabled = NOT enabled WHERE id = ?", (id,))

    def unsubscribe(self, id: str) -> None:
        """Forget a show. Copy records stay so its files are removed at the next sync."""
        self._run("DELETE FROM shows WHERE id = ?", (id,))

    # Episodes

    def episodes(self, show_id: str) -> list[Episode]:
        rows = self._run(
            "SELECT * FROM episodes WHERE show_id = ? ORDER BY sort_key DESC, rowid", (show_id,))
        return [_episode(row) for row in rows]

    def episode(self, id: str) -> Episode | None:
        rows = self._run("SELECT * FROM episodes WHERE id = ?", (id,))
        return _episode(rows[0]) if rows else None

    def toggle_pin(self, id: str) -> None:
        self._run("UPDATE episodes SET pinned = NOT pinned, skipped = 0 WHERE id = ?", (id,))

    def set_choice(self, id: str, pinned: bool = False, added: bool = False,
                   skipped: bool = False) -> None:
        self._run("UPDATE episodes SET pinned = ?, added = ?, skipped = ? WHERE id = ?",
                  (pinned, added, skipped, id))

    def clear_progress(self) -> None:
        """Forget what has been listened to."""
        with self._lock, self._db:
            self._db.execute("UPDATE episodes SET position_s = 0, finished = 0")
            self._db.execute("UPDATE books SET position_s = 0, finished = 0")
            self._db.execute("UPDATE other_places SET position_s = 0, finished = 0")

    def set_episode_error(self, id: str, error: str | None) -> None:
        self._run("UPDATE episodes SET error = ? WHERE id = ?", (error, id))

    def save_progress(self, progress: Iterable[tuple[str, int, bool]]) -> None:
        """Store (episode ID, position, finished). Finished never reverts."""
        with self._lock, self._db:
            self._db.executemany(
                "UPDATE episodes SET position_s = ?, finished = finished OR ? WHERE id = ?",
                [(position, finished, id) for id, position, finished in progress])

    # Books

    def books(self) -> list[Book]:
        return [_book(row) for row in self._run("SELECT * FROM books ORDER BY id")]

    def book(self, id: str) -> Book | None:
        rows = self._run("SELECT * FROM books WHERE id = ?", (id,))
        return _book(rows[0]) if rows else None

    def add_book(self, book: Book) -> None:
        """Add a book. If it is known, only note where its file is now, if the old one is gone."""
        with self._lock, self._db:
            row = self._db.execute("SELECT file FROM books WHERE id = ?", (book.id,)).fetchone()
            if row is None:
                self._db.execute("""INSERT INTO books (id, title, author, narrator, series, number, file, stem,
                                    duration_s, chapters) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)""",
                                 (book.id, book.title, book.author, book.narrator, book.series, book.number, book.file,
                                  book.stem, book.duration_s, json.dumps([asdict(c) for c in book.chapters])))
                self._db.execute("""UPDATE books SET (mark, position_s, finished) =
                                    (SELECT mark, position_s, finished FROM other_places WHERE id = books.id)
                                    WHERE id = ? AND id IN (SELECT id FROM other_places)""", (book.id,))
                self._db.execute("DELETE FROM other_places WHERE id = ?", (book.id,))
            elif not Path(row["file"]).is_file():
                self._db.execute("UPDATE books SET file = ?, error = NULL WHERE id = ?", (book.file, book.id))

    def edit_book(self, id: str, title: str, author: str, narrator: str,
                  series: str | None, number: str | None) -> None:
        self._run("UPDATE books SET title = ?, author = ?, narrator = ?, series = ?, number = ? WHERE id = ?",
                  (title, author, narrator, series, number, id))

    def want_books(self, ids: Iterable[str], wanted: bool) -> None:
        with self._lock, self._db:
            self._db.executemany("UPDATE books SET wanted = ?, error = NULL WHERE id = ?", [(wanted, id) for id in ids])

    def finish_book(self, id: str, finished: bool) -> None:
        """Mark a book finished or not started. The higher mark tells the player to follow."""
        self._run("UPDATE books SET finished = ?, position_s = 0, mark = mark + 1 WHERE id = ?", (finished, id))

    def set_book_error(self, id: str, error: str | None) -> None:
        self._run("UPDATE books SET error = ? WHERE id = ?", (error, id))

    def save_book_places(self, places: Iterable[tuple[str, int, int, bool]]) -> None:
        """Store (book ID, mark, position, finished) from a player.

        A lower mark is from before a change made here, so it is ignored. A higher
        one means this library lost its own, so it is taken over. Places in books that
        are not here are kept in case they are imported.
        """
        places = list(places)
        with self._lock, self._db:
            self._db.executemany(
                "UPDATE books SET mark = ?, position_s = ?, finished = ? WHERE id = ? AND mark <= ?",
                [(mark, position, finished, id, mark) for id, mark, position, finished in places])
            self._db.executemany(
                """INSERT INTO other_places SELECT ?1, ?2, ?3, ?4 WHERE ?1 NOT IN (SELECT id FROM books)
                   ON CONFLICT(id) DO UPDATE SET mark = excluded.mark, position_s = excluded.position_s,
                   finished = excluded.finished WHERE excluded.mark >= mark""", places)

    def remove_book(self, id: str) -> None:
        """Take a book off the list, keeping the place in case it returns.

        Copy records stay so its files are removed at the next sync.
        """
        with self._lock, self._db:
            self._db.execute("""INSERT OR REPLACE INTO other_places
                                SELECT id, mark, position_s, finished FROM books WHERE id = ?""", (id,))
            self._db.execute("DELETE FROM books WHERE id = ?", (id,))

    # Players and the files the app put on them

    def remember_device(self, id: str) -> None:
        self._run("INSERT OR IGNORE INTO devices VALUES (?)", (id,))

    def devices(self) -> set[str]:
        return {row["id"] for row in self._run("SELECT id FROM devices")}

    def copies(self, device_id: str) -> dict[str, int]:
        rows = self._run("SELECT path, size FROM copies WHERE device_id = ?", (device_id,))
        return {row["path"]: row["size"] for row in rows}

    def copied_paths(self) -> set[str]:
        """Paths of fully copied files on any player."""
        return {row["path"] for row in self._run("SELECT path FROM copies WHERE complete")}

    def record_copy(self, device_id: str, path: str, size: int, complete: bool = True) -> None:
        self._run("INSERT OR REPLACE INTO copies VALUES (?, ?, ?, ?)", (device_id, path, size, complete))

    def forget_copy(self, device_id: str, path: str) -> None:
        self._run("DELETE FROM copies WHERE device_id = ? AND path = ?", (device_id, path))

    # Other

    def get_meta(self, key: str) -> str | None:
        rows = self._run("SELECT value FROM meta WHERE key = ?", (key,))
        return rows[0]["value"] if rows else None

    def set_meta(self, key: str, value: str) -> None:
        self._run("INSERT OR REPLACE INTO meta VALUES (?, ?)", (key, value))


def _show(row: sqlite3.Row) -> Show:
    return Show(**{**dict(row), "enabled": bool(row["enabled"])})


def _episode(row: sqlite3.Row) -> Episode:
    values = dict(row)
    for key in ("pinned", "added", "skipped", "finished"):
        values[key] = bool(values[key])
    return Episode(**values)


def _book(row: sqlite3.Row) -> Book:
    values = dict(row)
    for key in ("wanted", "finished"):
        values[key] = bool(values[key])
    values["chapters"] = tuple(Chapter(**c) for c in json.loads(values["chapters"]))
    return Book(**values)

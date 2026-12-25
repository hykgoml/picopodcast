"""User-level operations. Blocking; the interface runs them in worker threads."""

import json
import threading
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from dataclasses import asdict, dataclass
from datetime import datetime
from pathlib import Path

import httpx

from . import apple, audio, book_files, books, feeds, sync, volumes
from .audio import AudioError, Stopped
from .banner import Step
from .card import Card, CardError
from .converter import Converter
from .feeds import FeedError
from .library import Library
from .models import Book, Episode, Show
from .naming import BOOKS_FOLDER, book_paths, show_id
from .selection import choose
from .settings import Settings

Report = Callable[[str], None]
DOWNLOADS = 2


def make_client() -> httpx.Client:
    return httpx.Client(follow_redirects=True, timeout=30, headers={"User-Agent": "podsync/0.1"})


@dataclass(frozen=True)
class View:
    """A show with everything the interface needs to draw it."""
    show: Show
    episodes: list[Episode]
    wanted: set[str]  # should be on the player
    present: set[str]  # was on it when last seen


@dataclass(frozen=True)
class CardItem:
    change: str  # "keep", "add" or "remove"
    show: str
    title: str
    item: Episode | Book | None = None


class Service:
    def __init__(self, library: Library, client: httpx.Client, cache: Path,
                 player_path: Path | None = None):
        self.library = library
        self.client = client
        self.cache = cache
        self.player_path = player_path
        self.stop = threading.Event()
        self.settings = Settings(library)
        self.converter = Converter(library, cache, self.stop)
        if player_path:
            self.library.remember_device(Card(player_path).set_up())

    # Subscriptions

    def subscribe(self, url: str) -> Show:
        url = feeds.normalize_url(url)
        feed = feeds.fetch(self.client, url)
        assert feed is not None  # no validators were sent, so never "unchanged"
        return self.library.save_feed(url, feed)

    def import_opml(self, path: Path, report: Report) -> tuple[int, list[str]]:
        urls = feeds.read_opml(path)
        return self.subscribe_all(
            [feeds.SearchResult(f"feed {n}", "", url) for n, url in enumerate(urls, 1)], report)

    def subscribe_all(self, shows: list[feeds.SearchResult], report: Report) -> tuple[int, list[str]]:
        """Subscribe to many shows. Returns how many worked and the names that failed."""
        failed = []
        for number, item in enumerate(shows, 1):
            if self.stop.is_set():
                raise Stopped
            report(Step(f"{number} of {len(shows)}: {item.title}", "", number - 1, len(shows)))
            try:
                show = self._subscribe_or_find(item)
                if item.store_id:
                    self.library.set_meta(f"apple:{item.store_id}", show.id)
            except FeedError as error:
                failed.append(f"{item.title} ({error})")
        return len(shows) - len(failed), failed

    def _subscribe_or_find(self, item: feeds.SearchResult) -> Show:
        try:
            return self.subscribe(item.feed_url)
        except FeedError:
            moved = feeds.current_address(self.client, item.store_id) if item.store_id else None
            if moved is None or moved == item.feed_url:
                raise
            return self.subscribe(moved)

    def apple_shows(self) -> list[feeds.SearchResult]:
        """Shows followed in Apple Podcasts that are not subscribed to here."""
        known = {show.id for show in self.library.shows()}
        return [show for show in apple.followed() if show_id(show.feed_url) not in known
                and self.library.get_meta(f"apple:{show.store_id}") not in known]

    def search(self, term: str) -> list[feeds.SearchResult]:
        return feeds.search(self.client, term)

    def refresh(self, report: Report) -> int:
        """Update every show. Returns how many failed."""
        failed = 0
        shows = self.library.shows()
        for number, show in enumerate(shows, 1):
            if self.stop.is_set():
                raise Stopped
            report(Step(f"{number} of {len(shows)}: {show.title}", "", number - 1, len(shows)))
            try:
                feed = feeds.fetch(self.client, show.feed_url, show.etag, show.modified)
                if self.library.show(show.id) is None:
                    continue  # unsubscribed meanwhile
                if feed:
                    self.library.save_feed(show.feed_url, feed)
                else:
                    self.library.set_show_error(show.id, None)
            except FeedError as error:
                self.library.set_show_error(show.id, str(error))
                failed += 1
        self.library.set_meta("refreshed", datetime.now().strftime("%Y-%m-%d %H:%M"))
        return failed

    # Selection

    def view(self, show: Show, copied: set[str] | None = None) -> View:
        episodes = self.library.episodes(show.id)
        copied = self.library.copied_paths() if copied is None else copied
        present = sync.on_player(copied, [(show, e) for e in episodes])
        return View(show, episodes, {e.id for e in choose(show, episodes, present)}, present)

    def views(self) -> list[View]:
        copied = self.library.copied_paths()
        return [self.view(show, copied) for show in self.library.shows()]

    def desired(self) -> list[tuple[Show, Episode]]:
        return [(v.show, e) for v in self.views() for e in v.episodes if e.id in v.wanted]

    def toggle_episode(self, id: str) -> None:
        """Make an episode wanted if it is not, or the reverse."""
        episode = self.library.episode(id)
        show = self.library.show(episode.show_id) if episode else None
        if not show:
            return

        def wanted() -> bool:
            return id in self.view(show).wanted
        if wanted():
            self.library.set_choice(id)
            if wanted():  # it was chosen automatically
                self.library.set_choice(id, skipped=True)
        else:
            self.library.set_choice(id)
            if not wanted():
                # A finished episode has to be pinned, or it would be dropped again at once.
                self.library.set_choice(id, pinned=episode.finished, added=not episode.finished)

    def contents(self, views: list[View]) -> list[CardItem]:
        """What is on the player, as last seen, and what the next sync will change."""
        items, matched = [], set()
        for v in views:
            for e in v.episodes:
                if e.id in v.present:
                    matched.add((v.show.folder.lower(), e.id[:8]))
                if e.id in v.wanted or e.id in v.present:
                    change = "remove" if e.id not in v.wanted else "keep" if e.id in v.present else "add"
                    items.append(CardItem(change, v.show.title, e.title, e))
        copied = self.library.copied_paths()
        stems = set()
        for book in self.bookshelf():
            present = self._has_book(copied, book)
            stems.add(f"{BOOKS_FOLDER}/{book.stem}".lower())
            if book.wanted or present:
                change = "remove" if not book.wanted else "keep" if present else "add"
                items.append(CardItem(change, book.series or "Book", book.title, book))
        for path in sorted(copied):
            folder, _, name = path.partition("/")
            if folder.lower() == BOOKS_FOLDER:
                if name.endswith(".mp3") and path.lower().removesuffix(".mp3") not in stems:
                    items.append(CardItem("remove", "Book", name))
            elif sync.key(path) not in matched:  # from a show no longer subscribed to
                items.append(CardItem("remove", folder, name))
        return items

    # Books

    def bookshelf(self) -> list[Book]:
        return sorted(self.library.books(), key=books.order)

    def find_books(self, path: Path, report: Report) -> books.Found:
        return books.find(path, self.library, self.stop, report)

    def add_books(self, found: list[Book]) -> None:
        for book in found:
            self.library.add_book(book)

    @staticmethod
    def _has_book(copied: set[str], book: Book) -> bool:
        return all(path in copied for path in book_paths(book.stem).values())

    def books_on_player(self) -> set[str]:
        """IDs of the books that were on the player when last seen."""
        copied = self.library.copied_paths()
        return {book.id for book in self.library.books() if self._has_book(copied, book)}

    def close(self) -> None:
        self.stop.set()
        self.converter.finish()

    # The player

    def player(self) -> Card | None:
        if self.player_path:
            return Card(self.player_path) if self.player_path.is_dir() else None
        return volumes.find_player(self.library.devices())

    def inspect(self, volume: volumes.Volume) -> int:
        """Check a volume can be a player. Returns how many episodes and books it already holds."""
        if not volume.is_fat32:
            raise CardError(f"{volume.name} is {volume.filesystem}. The player needs FAT32. "
                            "Reformatting a card erases it, so this app will not do that for you.")
        card = Card(volume.path)
        card.device_id()  # refuses damaged or newer cards
        return sum(path.endswith(".mp3") for path in card.scan())

    def adopt(self, root: Path) -> None:
        """Set up a card, taking over any episodes already on it."""
        try:
            card = Card(root)
            id = card.set_up()
            known = {path.lower() for path in self.library.copies(id)}
            for path, size in card.scan().items():
                if path.lower() not in known:
                    self.library.record_copy(id, path, size)
            self.settings.adopt(card.settings())
            self.library.remember_device(id)
        except OSError as error:
            raise CardError(f"Could not write to the card: {error.strerror}") from None

    # Sync

    def prepare(self, report: Report) -> tuple[Card, sync.Plan, str | None] | None:
        """Download what is needed and plan the sync.

        Returns the player, the plan and any warning, or None if no player is
        connected. In that case the downloads are done and ready for later.
        """
        errors: dict[str, str] = {}
        while True:
            card = self.player()
            if card:
                self._load_progress(card)
            self._download(card, report, errors)
            # Downloads take a while. Listening, pins or a new card can change what is wanted.
            card = self.player()
            if card is None:
                return None
            warning = self._load_progress(card)
            if not self._missing(card, errors):
                break
        desired = self.desired()
        audio.prune_cache(self.cache, {episode.id for _, episode in desired})
        wanted = [book for book in self.bookshelf() if book.wanted]
        book_files.prune(self.cache, {book.id for book in wanted})
        device_id = card.device_id()
        if device_id is None:
            raise CardError("The player was disconnected")
        plan = sync.build_plan(self.library, card, device_id, desired, self.cache, errors, wanted)
        self.converter.missing_from_player({book.id for book, _ in plan.late_books})
        return card, plan, warning

    def _load_progress(self, card: Card) -> str | None:
        cleared = self.settings.requests()["clear_progress"]
        entries, warning = card.progress(cleared)
        self.library.save_progress(entries)
        self.library.save_book_places(card.book_places(cleared))
        return warning

    def _missing(self, card: Card | None, errors: dict[str, str]) -> list[tuple[Show, Episode]]:
        """Wanted episodes that still need downloading, leaving out those that failed."""
        try:
            present = self._present(card)
        except OSError:
            raise CardError("The player was disconnected") from None
        return [(show, e) for show, e in self.desired() if e.id not in present and e.id not in errors
                and not audio.cached_path(self.cache, e.id).exists()]

    def _download(self, card: Card | None, report: Report, errors: dict[str, str]) -> None:
        """Fill the cache with wanted episodes the player lacks, adding failures to errors."""
        missing = self._missing(card, errors)
        parts: dict[int, float] = {}  # how much of each is done

        def fetch(number: int, show: Show, episode: Episode) -> None:
            if self.stop.is_set():
                raise Stopped
            def say(text: str) -> None:
                percent = text.rpartition(" ")[2]  # converting is quick next to downloading
                parts[number] = int(percent[:-1]) / 105 if percent.endswith("%") else parts.get(number, 0)
                report(Step(f"{number} of {len(missing)}: {episode.title} ({text})", "Downloading episodes",
                            sum(list(parts.values())), len(missing)))
            try:
                audio.prepare(self.client, episode, show.title, self.cache, self.stop,
                              say)
                self.library.set_episode_error(episode.id, None)
            except AudioError as error:
                errors[episode.id] = str(error)
                self.library.set_episode_error(episode.id, str(error))
            parts[number] = 1

        with ThreadPoolExecutor(DOWNLOADS) as pool:
            jobs = [pool.submit(fetch, n, show, e) for n, (show, e) in enumerate(missing, 1)]
        for job in jobs:
            job.result()

    def _present(self, card: Card | None) -> set[str]:
        """IDs of wanted episodes already intact on the player."""
        if card:
            recorded = self.library.copies(card.device_id() or "")
            paths = {path for path, size in recorded.items() if card.size(path) == size}
        else:
            paths = self.library.copied_paths()
        return sync.on_player(paths, self.desired())

    def apply(self, card: Card, plan: sync.Plan, report: Report) -> bool:
        """Carry out a plan. Returns False, changing nothing, if it is out of date."""
        if card.device_id() != plan.device_id:
            return False
        self._load_progress(card)
        planned = {e.episode.id for e in plan.keep + plan.add} | {e.id for e, _ in plan.failed}
        planned_books = {e.book.id for e in plan.keep_books + plan.add_books} | {b.id for b, _ in plan.late_books}
        if planned != {episode.id for _, episode in self.desired()} \
                or planned_books != {book.id for book in self.library.books() if book.wanted}:
            return False
        sync.apply_plan(self.library, card, plan, self.stop, report, self.settings.requests()["clear_progress"])
        self.send_settings(card)
        return True

    def capacity(self, card: Card) -> int:
        """Space for podcasts and books: what is free plus what they already use."""
        return card.free() + sum(self.library.copies(card.device_id() or "").values())

    def check_player(self) -> tuple[bool, int, bool]:
        """Returns (connected, bytes free, whether the player reported something new)."""
        card = self.player()
        if card is None:
            return False, 0, False
        self.library.set_meta("capacity", str(self.capacity(card)))
        status = card.status()
        report = json.dumps(asdict(status)) if status else None
        changed = report is not None and report != self.library.get_meta("player_status")
        if changed:
            self.library.set_meta("player_status", report)
        return True, card.free(), changed

    # Player settings and resets

    def connected_player(self) -> Card:
        card = self.player()
        if card is None:
            raise CardError("Connect the player first")
        return card

    def send_settings(self, card: Card) -> None:
        try:
            if card.device_id() not in self.library.devices():
                raise CardError("The player was disconnected")
            card.write_settings(self.settings.payload())
        except OSError as error:
            raise CardError(f"Could not write to the player: {error.strerror}") from None
        self.settings.mark_sent()

    def clear_progress(self) -> None:
        self.settings.request("clear_progress")
        self.library.clear_progress()

    def remove_all(self, card: Card, report: Report) -> int:
        """Delete every episode and book this app put on the player. Returns how many."""
        self._load_progress(card)  # the player forgets places in what is no longer there
        plan = sync.build_plan(self.library, card, card.device_id() or "", [], self.cache, {})
        sync.apply_plan(self.library, card, plan, self.stop, report, self.settings.requests()["clear_progress"])
        return sum(path.endswith(".mp3") for path in plan.remove)

    def reset_player(self, card: Card, report: Report) -> None:
        self.remove_all(card, report)
        self.settings.restore_defaults()
        self.settings.request("forget_headphones")
        self.clear_progress()
        self.send_settings(card)

    def eject(self, card: Card) -> bool:
        """Eject the player. Returns False if it is a plain folder."""
        if self.player_path:
            return False
        volumes.eject(card.root)
        return True

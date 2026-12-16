"""User-level operations. Blocking; the interface runs them in worker threads."""

import threading
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime
from pathlib import Path

import httpx

from . import apple, audio, feeds, sync, volumes
from .audio import AudioError, Stopped
from .card import Card, CardError
from .feeds import FeedError
from .library import Library
from .models import Episode, Show
from .naming import show_id
from .selection import choose

Report = Callable[[str], None]
DOWNLOADS = 2


def make_client() -> httpx.Client:
    return httpx.Client(follow_redirects=True, timeout=30, headers={"User-Agent": "podsync/0.1"})


class Service:
    def __init__(self, library: Library, client: httpx.Client, cache: Path,
                 player_path: Path | None = None):
        self.library = library
        self.client = client
        self.cache = cache
        self.player_path = player_path
        self.stop = threading.Event()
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
            report(f"Adding {number} of {len(shows)}: {item.title}")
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
            report(f"Refreshing {number} of {len(shows)}: {show.title}")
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

    def on_player(self, show: Show, episodes: list[Episode]) -> set[str]:
        """Episodes of a show that were last known to be on a player."""
        return sync.on_player(self.library.copied_paths(), [(show, e) for e in episodes])

    def chosen(self, show: Show, episodes: list[Episode]) -> set[str]:
        return {e.id for e in choose(episodes, show.keep, self.on_player(show, episodes))}

    def desired(self) -> list[tuple[Show, Episode]]:
        wanted = []
        for show in self.library.shows():
            episodes = self.library.episodes(show.id)
            chosen = self.chosen(show, episodes)
            wanted += [(show, episode) for episode in episodes if episode.id in chosen]
        return wanted

    def pending(self) -> tuple[int, int]:
        """How many episodes the next sync would add and remove, as last known."""
        wanted, paths = self.desired(), self.library.copied_paths()
        present = sync.on_player(paths, wanted)
        return len(wanted) - len(present), max(0, len(paths) - len(present))

    # The player

    def player(self) -> Card | None:
        if self.player_path:
            return Card(self.player_path) if self.player_path.is_dir() else None
        return volumes.find_player(self.library.devices())

    def inspect(self, volume: volumes.Volume) -> int:
        """Check a volume can be a player. Returns how many episodes it already holds."""
        if not volume.is_fat32:
            raise CardError(f"{volume.name} is {volume.filesystem}. The player needs FAT32. "
                            "Reformatting a card erases it, so this app will not do that for you.")
        card = Card(volume.path)
        card.device_id()  # refuses damaged or newer cards
        return len(card.scan())

    def adopt(self, root: Path) -> None:
        """Set up a card, taking over any episodes already on it."""
        try:
            card = Card(root)
            id = card.set_up()
            known = {path.lower() for path in self.library.copies(id)}
            for path, size in card.scan().items():
                if path.lower() not in known:
                    self.library.record_copy(id, path, size)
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
        device_id = card.device_id()
        if device_id is None:
            raise CardError("The player was disconnected")
        return card, sync.build_plan(self.library, card, device_id, desired, self.cache, errors), warning

    def _load_progress(self, card: Card) -> str | None:
        entries, warning = card.progress()
        self.library.save_progress(entries)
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

        def fetch(number: int, show: Show, episode: Episode) -> None:
            if self.stop.is_set():
                raise Stopped
            label = f"{number} of {len(missing)}: {episode.title}"
            try:
                audio.prepare(self.client, episode, show.title, self.cache, self.stop,
                              lambda text: report(f"{label} ({text})"))
                self.library.set_episode_error(episode.id, None)
            except AudioError as error:
                errors[episode.id] = str(error)
                self.library.set_episode_error(episode.id, str(error))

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
        if planned != {episode.id for _, episode in self.desired()}:
            return False
        sync.apply_plan(self.library, card, plan, self.stop, report)
        return True

    def eject(self, card: Card) -> bool:
        """Eject the player. Returns False if it is a plain folder."""
        if self.player_path:
            return False
        volumes.eject(card.root)
        return True

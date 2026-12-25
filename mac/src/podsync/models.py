from dataclasses import dataclass


@dataclass(frozen=True)
class Show:
    id: str
    feed_url: str
    title: str
    folder: str
    keep: int = 3
    enabled: bool = True
    etag: str | None = None
    modified: str | None = None
    error: str | None = None


@dataclass(frozen=True)
class Episode:
    id: str
    show_id: str
    title: str
    url: str
    filename: str
    published: str | None = None  # YYYY-MM-DD
    sort_key: int = 0  # Unix time, 0 if undated
    duration_s: int | None = None
    pinned: bool = False  # keep, even after it is finished
    added: bool = False  # chosen by hand, until it is finished
    skipped: bool = False  # left out by hand
    finished: bool = False
    position_s: int = 0
    error: str | None = None

    @property
    def in_progress(self) -> bool:
        return self.position_s > 0 and not self.finished


@dataclass(frozen=True)
class Chapter:
    title: str
    start_ms: int


@dataclass(frozen=True)
class Book:
    id: str
    title: str
    author: str
    narrator: str
    series: str | None
    number: str | None  # such as "6" or "1.5"
    file: str  # the original, which is never changed
    stem: str  # what its files on the card are called, without the ending
    duration_s: int
    chapters: tuple[Chapter, ...] = ()
    wanted: bool = False
    finished: bool = False
    position_s: int = 0
    mark: int = 0  # raised when this app, not the player, changes the place
    error: str | None = None

    @property
    def in_progress(self) -> bool:
        return self.position_s > 0 and not self.finished

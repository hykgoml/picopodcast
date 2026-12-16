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

"""Decides which episodes of a show belong on the player."""

from collections.abc import Collection, Iterable

from .models import Episode


def choose(episodes: Iterable[Episode], keep: int, on_player: Collection[str]) -> list[Episode]:
    """Pinned episodes, plus up to `keep` unplayed ones. Newest first.

    Episodes already on the player and partly played take priority, so a new
    release cannot displace something the user is in the middle of.
    """
    newest_first = sorted(episodes, key=lambda e: -e.sort_key)
    pinned = [e for e in newest_first if e.pinned]
    candidates = [e for e in newest_first if not (e.pinned or e.finished or e.skipped)]
    candidates.sort(key=lambda e: not (e.in_progress and e.id in on_player))
    return sorted(pinned + candidates[:keep], key=lambda e: -e.sort_key)

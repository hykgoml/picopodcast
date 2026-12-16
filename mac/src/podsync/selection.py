"""Decides which episodes of a show belong on the player."""

from collections.abc import Collection, Iterable

from .models import Episode, Show


def choose(show: Show, episodes: Iterable[Episode], on_player: Collection[str]) -> list[Episode]:
    """Episodes chosen by hand, plus the newest unplayed ones up to the show's limit. Newest first.

    Episodes already on the player and partly played take priority, so a new
    release cannot displace something the user is in the middle of. An episode
    left out by hand still uses up its place: leaving one out must not make an
    older one appear instead.
    """
    if not show.enabled:
        return []
    episodes = list(episodes)
    by_hand = [e for e in episodes if e.pinned or (e.added and not e.finished)]
    recent = [e for e in episodes if not (e.pinned or e.added or e.finished)]
    recent.sort(key=lambda e: (not (e.in_progress and e.id in on_player and not e.skipped), -e.sort_key))
    automatic = [e for e in recent[:show.keep] if not e.skipped]
    return sorted(by_hand + automatic, key=lambda e: -e.sort_key)

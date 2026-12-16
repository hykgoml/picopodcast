"""Reads the shows followed in Apple Podcasts on this Mac. Never writes to its database."""

import sqlite3
from pathlib import Path
from urllib.parse import quote

from .feeds import FeedError, SearchResult, clean, normalize_url

DATABASE = (Path.home() / "Library/Group Containers/243LU875E5.groups.com.apple.podcasts"
            / "Documents/MTLibrary.sqlite")


def followed(database: Path = DATABASE) -> list[SearchResult]:
    """Followed shows that have an ordinary web feed, by title."""
    try:
        db = sqlite3.connect(f"file:{quote(str(database))}?mode=ro", uri=True, timeout=5)
        try:
            rows = db.execute("SELECT ZTITLE, ZAUTHOR, ZFEEDURL, ZSTORECOLLECTIONID FROM ZMTPODCAST "
                              "WHERE ZSUBSCRIBED = 1 ORDER BY ZTITLE COLLATE NOCASE").fetchall()
        finally:
            db.close()
    except sqlite3.Error:
        raise FeedError("Could not read Apple Podcasts. Open it once, and if macOS asks, allow your "
                        "terminal to access data from other apps.") from None
    shows = []
    for title, author, url, store_id in rows:
        try:
            shows.append(SearchResult(clean(title, "Untitled"), clean(author, ""),
                                      normalize_url(url or ""), store_id or None))
        except FeedError:
            continue  # subscriber-only shows have no public feed
    return shows

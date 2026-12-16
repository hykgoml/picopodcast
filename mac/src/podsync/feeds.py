"""Podcast search, feed download and parsing, and OPML import.

Error messages never contain URLs, because private feeds keep tokens in them.
"""

import calendar
import time
import unicodedata
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path
from urllib.parse import urlsplit

import feedparser
import httpx

SEARCH_URL = "https://itunes.apple.com/search"
LOOKUP_URL = "https://itunes.apple.com/lookup"


class FeedError(Exception):
    pass


@dataclass(frozen=True)
class FeedItem:
    identity: str
    title: str
    url: str
    published: str | None = None
    sort_key: int = 0
    duration_s: int | None = None


@dataclass(frozen=True)
class Feed:
    title: str
    items: list[FeedItem] = field(default_factory=list)
    etag: str | None = None
    modified: str | None = None


@dataclass(frozen=True)
class SearchResult:
    title: str
    author: str
    feed_url: str
    store_id: int | None = None  # Apple's ID, for finding a show whose feed has moved


def clean(text: str | None, fallback: str) -> str:
    """One line of text without control characters, which could disturb a terminal."""
    text = "".join(" " if unicodedata.category(c) in ("Cc", "Cs") else c for c in text or "")
    return " ".join(text.split()) or fallback


def normalize_url(text: str) -> str:
    """Check a feed address and return it with an http or https scheme."""
    text = text.strip()
    if text.lower().startswith("feed://"):
        text = "https://" + text[7:]
    try:
        parts = urlsplit(text)
    except ValueError:
        raise FeedError("That is not a valid web address") from None
    if parts.scheme.lower() not in ("http", "https") or not parts.hostname:
        raise FeedError("A feed address must start with http:// or https://")
    return text


def describe(error: Exception) -> str:
    """A network error message that is safe to show and store."""
    if isinstance(error, httpx.HTTPStatusError):
        return f"Server returned HTTP {error.response.status_code}"
    if isinstance(error, httpx.TimeoutException):
        return "The server took too long to respond"
    return f"Network error ({type(error).__name__})"


def _get(client: httpx.Client, url: str, **kwargs) -> httpx.Response:
    try:
        response = client.get(url, **kwargs)
        if response.status_code != 304:
            response.raise_for_status()
        return response
    except (httpx.HTTPError, httpx.InvalidURL) as error:
        raise FeedError(describe(error)) from None


def fetch(client: httpx.Client, url: str, etag: str | None = None,
          modified: str | None = None) -> Feed | None:
    """Download and parse a feed. Returns None if it has not changed."""
    headers = {}
    if etag:
        headers["If-None-Match"] = etag
    if modified:
        headers["If-Modified-Since"] = modified
    response = _get(client, url, headers=headers)
    if response.status_code == 304:
        return None
    try:
        return parse(response.content, _validator(response, "etag"), _validator(response, "last-modified"))
    except FeedError:
        raise
    except Exception:  # feeds are arbitrary input; one bad one must not stop the rest
        raise FeedError("This feed could not be read") from None


def _validator(response: httpx.Response, name: str) -> str | None:
    value = response.headers.get(name)
    return value if value and value.isascii() else None  # must be sendable as a header


def parse(content: bytes, etag: str | None = None, modified: str | None = None) -> Feed:
    data = feedparser.parse(content)
    if not data.version:
        raise FeedError("This address is not a podcast feed")
    items = [item for entry in data.entries if (item := _item(entry))]
    return Feed(clean(data.feed.get("title"), "Untitled podcast"), items, etag, modified)


def _item(entry) -> FeedItem | None:
    url = next((e.href for e in entry.get("enclosures", []) if _is_audio(e)), None)
    if not url:
        return None
    when = entry.get("published_parsed") or entry.get("updated_parsed")
    sort_key = calendar.timegm(when) if when else 0
    return FeedItem(
        identity=clean(entry.get("id"), url),
        title=clean(entry.get("title"), "Untitled episode"),
        url=url,
        published=local_date(sort_key) if when else None,
        sort_key=sort_key,
        duration_s=_seconds(entry.get("itunes_duration")),
    )


def local_date(timestamp: int) -> str | None:
    """The date here, so an evening release is not shown as tomorrow's."""
    try:
        return time.strftime("%Y-%m-%d", time.localtime(timestamp))
    except (ValueError, OverflowError, OSError):
        return None


def _is_audio(enclosure) -> bool:
    try:
        href = normalize_url(enclosure.get("href") or "")
        href.encode()
    except (FeedError, UnicodeEncodeError):
        return False
    path = urlsplit(href).path.lower()
    return enclosure.get("type", "").startswith("audio/") or path.endswith((".mp3", ".m4a"))


def _seconds(text: str | None) -> int | None:
    """Parse "3120", "52:00" or "1:02:03"."""
    try:
        total = 0
        for part in (text or "").strip().split(":"):
            total = total * 60 + int(float(part))
        return total if 0 < total < 10_000_000 else None
    except (ValueError, OverflowError):
        return None


def search(client: httpx.Client, term: str) -> list[SearchResult]:
    response = _get(client, SEARCH_URL, params={"media": "podcast", "limit": 20, "term": term})
    try:
        found = response.json()["results"]
    except (ValueError, KeyError, TypeError):
        raise FeedError("The podcast directory sent an unreadable reply") from None
    return [SearchResult(clean(r.get("collectionName"), "Untitled"), clean(r.get("artistName"), ""), r["feedUrl"])
            for r in found if r.get("feedUrl")]


def current_address(client: httpx.Client, store_id: int) -> str | None:
    """The feed address Apple's directory lists for a show now."""
    try:
        found = _get(client, LOOKUP_URL, params={"id": store_id}).json()["results"]
        return normalize_url(found[0]["feedUrl"])
    except (FeedError, ValueError, KeyError, IndexError, TypeError, AttributeError):
        return None


def read_opml(path: Path) -> list[str]:
    """Feed addresses from an OPML file, in order and without duplicates."""
    try:
        root = ET.parse(path).getroot()
    except (ET.ParseError, OSError, ValueError):
        raise FeedError("Could not read that OPML file") from None
    urls = []
    for outline in root.iter("outline"):
        try:
            urls.append(normalize_url(outline.get("xmlUrl") or ""))
        except FeedError:
            continue
    if not urls:
        raise FeedError("That file contains no podcast feeds")
    return list(dict.fromkeys(urls))

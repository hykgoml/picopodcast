import time

import httpx
import pytest

from podsync import feeds

RSS = b"""<?xml version="1.0"?>
<rss version="2.0" xmlns:itunes="http://www.itunes.com/dtds/podcast-1.0.dtd"><channel>
<title>My  Show</title>
<item><title>Two</title><guid>g2</guid><pubDate>Mon, 14 Dec 2026 10:00:00 GMT</pubDate>
 <itunes:duration>1:02:03</itunes:duration>
 <enclosure url="https://cdn.example/2.mp3?t=1" type="audio/mpeg" length="1"/></item>
<item><title>No guid</title><enclosure url="https://cdn.example/1.m4a" type=""/></item>
<item><title>Video</title><guid>v</guid><enclosure url="https://cdn.example/v.mp4" type="video/mp4"/></item>
<item><title>Local</title><guid>l</guid><enclosure url="file:///etc/passwd" type="audio/mpeg"/></item>
<item><title>Text only</title><guid>t</guid></item>
</channel></rss>"""


def client(handler):
    return httpx.Client(transport=httpx.MockTransport(handler))


def test_parse():
    feed = feeds.parse(RSS)
    assert feed.title == "My Show"
    two, no_guid = feed.items
    assert (two.identity, two.published, two.duration_s) == ("g2", "2026-12-14", 3723)
    assert two.sort_key > 0
    assert no_guid.identity == no_guid.url == "https://cdn.example/1.m4a"
    assert (no_guid.published, no_guid.sort_key, no_guid.duration_s) == (None, 0, None)


def test_web_page_is_not_a_feed():
    with pytest.raises(feeds.FeedError, match="not a podcast feed"):
        feeds.parse(b"<html><body>hello</body></html>")


def test_fetch_sends_validators_and_handles_unchanged():
    def handler(request):
        assert request.headers["if-none-match"] == '"e"'
        assert request.headers["if-modified-since"] == "then"
        return httpx.Response(304)
    assert feeds.fetch(client(handler), "https://x/f", '"e"', "then") is None


def test_fetch_returns_validators():
    feed = feeds.fetch(client(lambda r: httpx.Response(200, content=RSS, headers={"etag": "new"})), "https://x/f")
    assert feed.etag == "new" and feed.modified is None


@pytest.mark.parametrize("handler", [
    lambda r: httpx.Response(404),
    lambda r: (_ for _ in ()).throw(httpx.ConnectError(f"failed for {r.url}")),
])
def test_errors_do_not_reveal_the_url(handler):
    with pytest.raises(feeds.FeedError) as caught:
        feeds.fetch(client(handler), "https://x/private?token=SECRET")
    assert "SECRET" not in str(caught.value)


def test_search():
    def handler(request):
        assert request.url.params["term"] == "radio lab"
        return httpx.Response(200, json={"results": [
            {"collectionName": "Radiolab", "artistName": "WNYC", "feedUrl": "https://x/r"},
            {"collectionName": "No feed"}]})
    assert feeds.search(client(handler), "radio lab") == [
        feeds.SearchResult("Radiolab", "WNYC", "https://x/r")]


def test_opml_nested_and_duplicates(tmp_path):
    path = tmp_path / "subs.opml"
    path.write_text("""<opml version="2.0"><body><outline text="Group">
      <outline xmlUrl="https://a/f"/><outline xmlUrl="feed://b/f"/></outline>
      <outline xmlUrl="https://a/f"/><outline xmlUrl="file:///etc/passwd"/></body></opml>""")
    assert feeds.read_opml(path) == ["https://a/f", "https://b/f"]


def test_bad_opml(tmp_path):
    path = tmp_path / "bad.opml"
    path.write_text("nope")
    with pytest.raises(feeds.FeedError):
        feeds.read_opml(path)


@pytest.mark.parametrize("text", ["", "hello", "ftp://x/f", "https://", "file:///x", "http://[bad"])
def test_invalid_addresses(text):
    with pytest.raises(feeds.FeedError):
        feeds.normalize_url(text)


@pytest.mark.parametrize("text,expected", [
    ("3120", 3120), ("52:00", 3120), ("1:00:00", 3600), ("", None), (None, None), ("abc", None), ("0", None)])
def test_seconds(text, expected):
    assert feeds._seconds(text) == expected


def test_dates_are_local(monkeypatch):
    monkeypatch.setenv("TZ", "America/New_York")
    time.tzset()
    try:
        late = RSS.replace(b"Mon, 14 Dec 2026 10:00", b"Tue, 15 Dec 2026 03:00")
        assert feeds.parse(late).items[0].published == "2026-12-14"
    finally:
        monkeypatch.undo()
        time.tzset()


def test_control_characters_are_removed():
    assert feeds.clean("a\x1b[31mb\n c", "x") == "a [31mb c"
    assert feeds.clean(None, "x") == "x"


def test_malformed_items_do_not_break_a_feed():
    bad = RSS.replace(b"https://cdn.example/1.m4a", b"http://[bad/1.mp3").replace(b"1:02:03", b"9" * 40)
    item, = feeds.fetch(client(lambda r: httpx.Response(200, content=bad)), "https://x/f").items
    assert item.duration_s is None


def test_unreadable_character_is_a_feed_error():
    bad = RSS.replace(b"<title>Two", b"<title>T&#xD800;wo")
    with pytest.raises(feeds.FeedError, match="could not be read"):
        feeds.fetch(client(lambda r: httpx.Response(200, content=bad)), "https://x/f")


def test_unsendable_validator_is_dropped():
    reply = httpx.Response(200, content=RSS, headers=[(b"etag", "é".encode())])
    assert feeds.fetch(client(lambda r: reply), "https://x/f").etag is None


def test_parser_crash_is_a_feed_error(monkeypatch):
    monkeypatch.setattr(feeds, "parse", lambda *a: 1 / 0)
    with pytest.raises(feeds.FeedError, match="could not be read"):
        feeds.fetch(client(lambda r: httpx.Response(200, content=RSS)), "https://x/f")

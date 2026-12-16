import sqlite3

import httpx
import pytest
from test_service import Web
from test_tui import until

from podsync import apple
from podsync.feeds import FeedError
from podsync.service import Service
from podsync.dialogs import PickScreen
from podsync.tui import PodsyncApp


@pytest.fixture
def database(tmp_path):
    path = tmp_path / "Group Containers #1" / "MTLibrary.sqlite"
    path.parent.mkdir()
    db = sqlite3.connect(path)
    db.execute("CREATE TABLE ZMTPODCAST (ZTITLE, ZAUTHOR, ZFEEDURL, ZSUBSCRIBED, ZSTORECOLLECTIONID)")
    db.executemany("INSERT INTO ZMTPODCAST VALUES (?, ?, ?, ?, ?)", [
        ("Pod", "Me", "https://pod/feed", 1, 7), ("Another", None, "https://pod/other", 1, 8),
        ("Unfollowed", "", "https://pod/x", 0, 9), ("Subscriber only", "", None, 1, 10),
        ("Internal", "", "internal://1", 1, None)])
    db.commit()
    db.close()
    return path


def test_followed_shows_only(database):
    before = database.read_bytes()
    assert [(s.title, s.feed_url) for s in apple.followed(database)] == [
        ("Another", "https://pod/other"), ("Pod", "https://pod/feed")]
    assert database.read_bytes() == before


def test_missing_or_changed_database(tmp_path):
    with pytest.raises(FeedError, match="Apple Podcasts"):
        apple.followed(tmp_path / "none.sqlite")
    assert not (tmp_path / "none.sqlite").exists()
    sqlite3.connect(tmp_path / "empty.sqlite").close()
    with pytest.raises(FeedError, match="Apple Podcasts"):
        apple.followed(tmp_path / "empty.sqlite")


def test_moved_feed_is_found_once(database, library, tone, tmp_path, monkeypatch):
    real = apple.followed
    monkeypatch.setattr(apple, "followed", lambda: [s for s in real(database) if s.title == "Pod"])
    web = Web(tone)
    web.broken.add("/feed")

    def reply(request):
        if request.url.host == "itunes.apple.com":
            assert request.url.params["id"] == "7"
            return httpx.Response(200, json={"results": [{"feedUrl": "https://pod/moved"}]})
        return web.reply(request)
    service = Service(library, httpx.Client(transport=httpx.MockTransport(reply)), tmp_path / "cache")
    assert service.subscribe_all(service.apple_shows(), lambda text: None) == (1, [])
    assert library.shows()[0].feed_url == "https://pod/moved"
    assert service.apple_shows() == []


async def test_import_screen(database, library, tone, tmp_path, monkeypatch):
    real = apple.followed
    monkeypatch.setattr(apple, "followed", lambda: real(database))
    root = tmp_path / "player"
    root.mkdir()
    app = PodsyncApp(Service(library, Web(tone).client, tmp_path / "cache", root))
    async with app.run_test(size=(120, 40)) as pilot:
        await pilot.press("i")
        await until(pilot, lambda: isinstance(app.screen, PickScreen))
        await pilot.press("space", "i")  # leave out "Another"
        await until(pilot, lambda: app.shows.row_count == 1 and not app.busy)
        assert library.shows()[0].feed_url == "https://pod/feed"
        await pilot.press("i")
        await until(pilot, lambda: isinstance(app.screen, PickScreen))
        assert app.screen.choices == ["Another"]

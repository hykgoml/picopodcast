import threading

import httpx
import pytest
from test_service import Web, titles

from podsync.service import Service
from podsync.tui import AddScreen, ConfirmScreen, PodsyncApp, duration_text


@pytest.fixture
def web(tone):
    return Web(tone)


@pytest.fixture
def root(tmp_path):
    path = tmp_path / "player"
    path.mkdir()
    return path


@pytest.fixture
def app(library, web, tmp_path, root):
    return PodsyncApp(Service(library, web.client, tmp_path / "cache", root))


async def until(pilot, condition):
    for _ in range(200):
        await pilot.pause(0.02)
        if condition():
            return
    raise AssertionError("timed out")


def message(app):
    return str(app.query_one("#message").render())


def states(app):
    return [str(app.table.get_row_at(i)[0]) for i in range(app.table.row_count)]


async def add_by_url(app, pilot):
    await pilot.press("a")
    await pilot.press(*"https://pod/feed", "enter")
    await until(pilot, lambda: app.table.row_count == 4 and not app.busy)


async def test_add_by_address_and_sync(app, root):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        assert states(app) == ["↓ queued"] * 3 + [""]
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")
        assert titles(root) == ["Ep 4", "Ep 3", "Ep 2"]
        assert states(app) == ["● on player"] * 3 + [""]


async def test_declining_a_sync_changes_nothing(app, root):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("n")
        await pilot.pause()
        assert not (root / "podcasts/library.json").exists()


async def test_pin_skip_and_keep(app):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("minus", "minus")
        assert states(app) == ["↓ queued", "", "", ""]
        await pilot.press("tab", "x", "down", "down", "p")
        assert states(app) == ["- skipped", "↓ queued", "★ pinned, queued", ""]
        await pilot.press("p", "plus")
        assert states(app) == ["- skipped", "↓ queued", "↓ queued", ""]


async def test_unsubscribe_asks_first(app, library):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("u", "n")
        assert len(library.shows()) == 1
        await pilot.press("u", "y")
        await pilot.pause()
        assert library.shows() == [] and app.table.row_count == 0


async def test_search_and_bracketed_titles(library, web, tmp_path, root):
    def reply(request):
        if request.url.host == "itunes.apple.com":
            return httpx.Response(200, json={"results": [
                {"collectionName": "[bold]Pod[/nope]", "artistName": "[x", "feedUrl": "https://pod/feed"}]})
        return httpx.Response(200, text='<rss version="2.0"><channel><title>[/x] Pod [red]</title><item>'
                              '<title>[/b] One [link=x]</title><enclosure url="https://c/1.mp3" type="audio/mpeg"/>'
                              '</item></channel></rss>')
    client = httpx.Client(transport=httpx.MockTransport(reply))
    app = PodsyncApp(Service(library, client, tmp_path / "cache", root))
    async with app.run_test(size=(120, 40)) as pilot:
        await pilot.press("a", "p", "o", "d", "enter")
        await until(pilot, lambda: isinstance(app.screen, AddScreen) and app.screen.results)
        await pilot.press("enter")
        await until(pilot, lambda: app.table.row_count == 1 and not app.busy)
        assert str(app.table.get_row_at(0)[3]) == "[/b] One [link=x]"
        await pilot.press("u")
        await pilot.pause()


async def test_feed_error_is_shown(app, web):
    web.broken.add("/feed")
    async with app.run_test(size=(120, 40)) as pilot:
        await pilot.press("a", *"https://pod/feed", "enter")
        await until(pilot, lambda: len(app._notifications) == 1)
        assert "HTTP 500" in next(iter(app._notifications)).message


async def test_waits_for_player_then_continues(app, root):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        away = root.rename(root.with_name("away"))
        await pilot.press("s")
        await until(pilot, lambda: app.waiting)
        away.rename(root)
        app.check_player()
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")


async def test_quit_while_busy_asks(app):
    release = threading.Event()
    async with app.run_test(size=(120, 40)) as pilot:
        app.run_job(lambda report: release.wait(5), lambda result: None)
        await pilot.press("q")
        assert isinstance(app.screen, ConfirmScreen)
        release.set()
        await pilot.press("n")
        await until(pilot, lambda: not app.busy)


def test_duration_text():
    assert [duration_text(s) for s in (None, 3120, 3600, 3599)] == ["", "52m", "1h 00m", "1h 00m"]


async def test_plan_waits_for_an_open_dialog(app):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("s", "a")
        await until(pilot, lambda: app.waiting)
        assert isinstance(app.screen, AddScreen)
        await pilot.press("y", "escape")
        app.check_player()
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))


async def test_long_plan_scrolls_and_keeps_buttons_visible(app):
    async with app.run_test(size=(80, 24)) as pilot:
        app.push_screen(ConfirmScreen("\n".join(f"line {n}" for n in range(60)), "Sync"))
        await pilot.pause()
        assert app.screen.query_one("#yes").region.bottom <= 24
        await pilot.press("pagedown")
        await pilot.pause(0.5)
        assert app.screen.query_one("VerticalScroll").scroll_y > 0


async def test_odd_search_text_does_not_crash(app):
    async with app.run_test(size=(120, 40)) as pilot:
        await pilot.press("a", "tilde", "f", "o", "o", "enter")
        await pilot.pause(0.2)
        assert isinstance(app.screen, AddScreen)

import json
import threading
from datetime import date

import httpx
import pytest
from test_service import Web, titles

from podsync.service import Service
from podsync.banner import Step, time_left
from podsync.sync import SyncError
from podsync.dialogs import AddScreen, ConfirmScreen
from podsync.tui import PodsyncApp, date_text, duration_text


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


def ticks(app):
    return "".join("x" if str(app.table.get_row_at(i)[0]) == "[x]" else "." for i in range(app.table.row_count))


def states(app):
    return [str(app.table.get_row_at(i)[3]) for i in range(app.table.row_count)]


def settings_text(app):
    return "\n".join(str(o.prompt) for o in app.settings_list.options)


async def choose_setting(app, pilot, id):
    app.settings_list.highlighted = app.settings_list.get_option_index(id)
    await pilot.press("enter")


async def add_by_url(app, pilot):
    await pilot.press("a")
    await pilot.press(*"https://pod/feed", "enter")
    await until(pilot, lambda: app.table.row_count == 4 and not app.busy)


async def test_add_by_address_and_sync(app, root):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        assert states(app) == ["to add"] * 3 + [""]
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")
        assert titles(root) == ["Ep 4", "Ep 3", "Ep 2"]
        assert states(app) == ["on player"] * 3 + [""]


async def test_declining_a_sync_changes_nothing(app, root):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("n")
        await pilot.pause()
        assert not (root / "podcasts/library.json").exists()


async def test_ticking_episodes_and_shows(app):
    async with app.run_test(size=(140, 40)) as pilot:
        await add_by_url(app, pilot)
        assert ticks(app) == "xxx."
        assert "Selected: 3 episodes" in str(app.query_one("#totals").render())
        await pilot.press("tab", "space", "down", "down", "down", "space")
        assert ticks(app) == ".xxx"
        assert app.selected_episode() == app.views[0].episodes[3].id
        await pilot.press("shift+tab", "minus", "minus", "minus")
        assert ticks(app) == "...x"
        await pilot.press("space")
        assert ticks(app) == "...." and str(app.shows.get_row_at(0)[0]) == "[ ]"
        await pilot.press("tab", "space")
        assert ticks(app) == "...."  # the show is off
        await pilot.press("shift+tab", "space")
        assert ticks(app) == "...x"


async def test_filter(app):
    async with app.run_test(size=(140, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("tab", "slash", "e", "p", "space", "3")
        assert app.table.row_count == 1
        await pilot.press("enter", "space")
        assert ticks(app) == "."
        await pilot.press("escape")
        assert ticks(app) == "x.x." and app.focused is app.table


async def test_on_player_tab(app):
    async with app.run_test(size=(140, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("3")
        await pilot.pause()
        assert [app.contents.get_row_at(i)[0] for i in range(app.contents.row_count)] == ["+ add"] * 3
        await pilot.press("space", "a")  # choosing keys do nothing here
        assert not app.dialog_open() and ticks(app) == "xxx."


async def test_settings_and_pairing(app, root):
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("4")
        await pilot.pause()
        assert "has not reported yet" in settings_text(app)
        await pilot.press("right")
        assert app.service.settings.values()["skip_back_s"] == 30
        await choose_setting(app, pilot, "reset:pair_headphones")
        await pilot.press("y")
        await until(pilot, lambda: not app.busy and "Press w" in message(app))
        assert "Pair new headphones...  (waiting for the player)" in settings_text(app)
        await pilot.press("w")
        await until(pilot, lambda: message(app) == "Settings sent.")
        data = json.loads((root / "podcasts/settings.json").read_text())
        assert data["requests"]["pair_headphones"] == 1 and data["settings"]["skip_back_s"] == 30
        # The player starts, pairs, and reports back.
        (root / "podcasts/player.json").write_text(json.dumps({"version": 1, "handled": {"pair_headphones": 1},
            "headphones": [{"name": "EarFun [x]\x1b", "working": True}, {"name": "Old", "working": False}, 5]}))
        app.check_player()
        await until(pilot, lambda: "EarFun [x], Old (needs pairing again)" in settings_text(app))
        assert "waiting" not in settings_text(app)


async def test_remove_all(app, root):
    async with app.run_test(size=(140, 40)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")
        await pilot.press("4")
        await pilot.pause()
        await choose_setting(app, pilot, "reset:remove_all")
        await pilot.press("n")
        assert len(titles(root)) == 3
        await choose_setting(app, pilot, "reset:remove_all")
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Removed 3 episodes and books from the player")
        assert titles(root) == [] and ticks(app) == "xxx."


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
        assert str(app.table.get_row_at(0)[4]) == "[/b] One [link=x]"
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
        assert message(app).startswith("Nothing is on the player yet.") and "Press 4, then d" in message(app)
        away.rename(root)
        app.check_player()
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")


async def test_says_how_to_set_up_the_first_card(library, web, tmp_path):
    app = PodsyncApp(Service(library, web.client, tmp_path / "cache"))
    async with app.run_test(size=(60, 24)) as pilot:
        await add_by_url(app, pilot)
        await pilot.press("s")
        await until(pilot, lambda: app.waiting)
        assert "press 4 and d to set it up" in message(app)
        await until(pilot, lambda: app.query_one("#message").size.height == 2)  # all of it shows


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


async def test_everything_fits_a_small_terminal(app):
    async with app.run_test(size=(80, 24)) as pilot:
        await add_by_url(app, pilot)
        for key, id in (("1", "#totals"), ("2", "#book-totals"), ("3", "#contents"), ("4", "#sent")):
            await pilot.press(key)
            await pilot.pause(0.1)
            for widget in (id, "#message", "#player"):
                region = app.query_one(widget).region
                assert region.height and region.bottom < 24


async def test_player_tab_opens_at_the_top(app, web):
    async with app.run_test(size=(80, 24)) as pilot:
        await add_by_url(app, pilot)
        web.count = 28
        await pilot.press("r")
        await until(pilot, lambda: app.table.row_count == 28 and not app.busy)
        await pilot.press(*["plus"] * 28)
        await pilot.press("tab", "home", "space", "space", "3")
        await pilot.pause(0.5)
        assert app.contents.row_count == 28
        assert app.contents.cursor_row == 0 and app.contents.scroll_y == 0


def banner(app):
    return str(app.banner.render())


async def test_syncing_cannot_be_missed(app, root, monkeypatch):
    go, seen = threading.Event(), []
    real = Service.apply

    def slow(self, card, plan, report):
        report(Step("Episode 2 of 3: Ep 3", "Copying to the player", 30e6, 120e6, in_bytes=True))
        go.wait(5)
        return real(self, card, plan, lambda step: (seen.append(step), report(step)))
    monkeypatch.setattr(Service, "apply", slow)
    async with app.run_test(size=(80, 24)) as pilot:
        assert not app.banner.display
        await add_by_url(app, pilot)
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        assert not app.banner.display  # the question has the screen to itself
        await pilot.press("y")
        await until(pilot, lambda: "25%" in banner(app))
        assert "SYNCING · Copying to the player" in banner(app) and "Episode 2 of 3" in banner(app)
        assert "30 MB of 120 MB" in banner(app)
        for key in "1234":  # on every tab, across the whole width
            await pilot.press(key)
            await pilot.pause(0.1)
            assert app.banner.region.height == 5 and app.banner.region.width == 80
        go.set()
        await until(pilot, lambda: "SYNCED" in banner(app))
        assert "Copied 3 episodes" in banner(app) and app.banner.has_class("done")
        copying = [step for step in seen if step.in_bytes]
        assert [s.done for s in copying] == sorted(s.done for s in copying) and copying[-1].done < copying[-1].total
        for key in ("2", "escape"):
            await pilot.press(key)
        await until(pilot, lambda: not app.banner.display)


async def test_banner_when_waiting_and_when_a_sync_fails(app, root, monkeypatch):
    async with app.run_test(size=(120, 40)) as pilot:
        await add_by_url(app, pilot)
        away = root.rename(root.with_name("away"))
        await pilot.press("s")
        await until(pilot, lambda: "WAITING FOR YOUR PLAYER" in banner(app) and app.banner.display)
        await pilot.press("s")
        await until(pilot, lambda: not app.banner.display)
        away.rename(root)

        def fail(*_):
            raise SyncError("The sync was interrupted")
        monkeypatch.setattr(Service, "apply", fail)
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        await pilot.press("y")
        await until(pilot, lambda: "DID NOT FINISH" in banner(app))
        assert "interrupted" in banner(app) and app.banner.display


def test_time_left():
    assert [time_left(s) for s in (5, 240, 9000)] == \
        ["less than a minute left", "about 4 min left", "about 2.5 hours left"]


def test_dates():
    assert date_text(None) == "" and date_text("2020-03-05") == "Mar 2020"
    assert date_text(f"{date.today().year}-03-05") == "Mar 05"

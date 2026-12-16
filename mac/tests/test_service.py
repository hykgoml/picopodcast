import json
import plistlib

import httpx
import pytest

from podsync import volumes
from podsync.card import Card, CardError
from podsync.service import Service
from podsync.volumes import Volume, find_player

ITEM = """<item><title>Ep {n}</title><guid>g{n}</guid><pubDate>{n:02} Dec 2026 10:00:00 GMT</pubDate>
<enclosure url="https://cdn/{n}.mp3" type="audio/mpeg"/></item>"""


class Web:
    """A pretend internet with one feed at https://pod/feed."""

    def __init__(self, tone):
        self.tone, self.count, self.broken, self.requests = tone, 4, set(), []
        self.client = httpx.Client(transport=httpx.MockTransport(self.reply))

    def reply(self, request):
        self.requests.append(str(request.url))
        if request.url.path in self.broken:
            return httpx.Response(500)
        if request.url.host == "pod":
            items = "".join(ITEM.format(n=n) for n in range(1, self.count + 1))
            return httpx.Response(200, text=f'<rss version="2.0"><channel><title>Pod</title>{items}</channel></rss>')
        return httpx.Response(200, content=self.tone)


@pytest.fixture
def web(tone):
    return Web(tone)


@pytest.fixture
def root(tmp_path):
    path = tmp_path / "player"
    path.mkdir()
    return path


@pytest.fixture
def service(library, web, tmp_path, root):
    s = Service(library, web.client, tmp_path / "cache", root)
    s.subscribe("https://pod/feed")
    return s


def quiet(text):
    pass


def run(service):
    card, plan, warning = service.prepare(quiet)
    service.apply(card, plan, quiet)
    return plan, warning


def titles(root):
    data = json.loads((root / "podcasts/library.json").read_text())
    return [e["title"] for s in data["shows"] for e in s["episodes"]]


def test_whole_flow(service, web, root):
    run(service)
    assert titles(root) == ["Ep 4", "Ep 3", "Ep 2"]
    # The user finishes one, is partway through another, and a new one is released.
    by_title = {e.title: e for e in service.library.episodes(service.library.shows()[0].id)}
    (root / "podcasts/progress.json").write_text(json.dumps({"version": 1, "episodes": {
        by_title["Ep 4"].id: {"position_s": 2, "finished": True},
        by_title["Ep 2"].id: {"position_s": 1, "finished": False}}}))
    web.count = 5
    assert service.refresh(quiet) == 0
    run(service)
    assert titles(root) == ["Ep 5", "Ep 3", "Ep 2"]


def test_cache_is_pruned_but_nothing_is_downloaded_twice(service, web):
    run(service)
    web.requests.clear()
    plan, _ = run(service)
    assert web.requests == [] and len(plan.keep) == 3


def test_unsubscribe_empties_the_player(service, root):
    run(service)
    service.library.unsubscribe(service.library.shows()[0].id)
    plan, _ = run(service)
    assert len(plan.remove) == 3 and titles(root) == []


def test_download_failure_is_shown_then_retried(service, web, root):
    web.broken.add("/3.mp3")
    plan, _ = run(service)
    episode, reason = plan.failed[0]
    assert (episode.title, reason) == ("Ep 3", "Server returned HTTP 500")
    assert service.library.episode(episode.id).error == reason
    web.broken.clear()
    run(service)
    assert titles(root) == ["Ep 4", "Ep 3", "Ep 2"]
    assert service.library.episode(episode.id).error is None


def test_damaged_progress_gives_a_warning(service, root):
    (root / "podcasts/progress.json").write_text("{")
    _, warning = run(service)
    assert "damaged" in warning


def test_refresh_failure_keeps_episodes(service, web):
    web.broken.add("/feed")
    assert service.refresh(quiet) == 1
    show, = service.library.shows()
    assert show.error == "Server returned HTTP 500" and len(service.library.episodes(show.id)) == 4


def test_downloads_finish_without_a_player(service, root, tmp_path):
    service.player_path = tmp_path / "absent"
    assert service.prepare(quiet) is None
    assert len(list(service.cache.glob("*.mp3"))) == 3


def test_opml_counts_failures(service, web, tmp_path):
    web.broken.add("/bad")
    file = tmp_path / "s.opml"
    file.write_text('<opml><body><outline xmlUrl="https://pod/two"/><outline xmlUrl="https://pod/bad"/></body></opml>')
    added, failed = service.import_opml(file, quiet)
    assert added == 1 and failed == ["feed 2 (Server returned HTTP 500)"]


def test_only_remembered_players_are_found(tmp_path):
    (tmp_path / "other").mkdir()
    card = tmp_path / "mine"
    card.mkdir()
    id = Card(card).set_up()
    assert find_player(set(), tmp_path) is None
    assert find_player({id}, tmp_path).root == card
    assert find_player({id}, tmp_path / "missing") is None


def test_setup_refuses_other_formats_and_adopts_episodes(service, root):
    with pytest.raises(CardError, match="FAT32"):
        service.inspect(Volume("BIG", root, "ExFAT"))
    folder = root / "podcasts" / "Pod"
    folder.mkdir()
    (folder / "Ep [12345678].mp3").write_bytes(b"123")
    assert service.inspect(Volume("CARD", root, "MS-DOS FAT32")) == 1
    service.adopt(root)
    assert service.library.copies(Card(root).device_id()) == {"Pod/Ep [12345678].mp3": 3}


def test_removable_volumes(tmp_path, monkeypatch):
    info = {
        "CARD": {"VolumeName": "CARD", "RemovableMediaOrExternalDevice": True, "WritableVolume": True,
                 "FilesystemName": "MS-DOS FAT32"},
        "System": {"VolumeName": "System", "RemovableMediaOrExternalDevice": False, "WritableVolume": True}}
    for name in info:
        (tmp_path / name).mkdir()
    (tmp_path / "link").symlink_to(tmp_path / "CARD")
    monkeypatch.setattr(volumes, "VOLUMES", tmp_path)
    monkeypatch.setattr(volumes, "_diskutil", lambda *a: plistlib.dumps(info[a[-1].rsplit("/", 1)[1]]))
    found, = volumes.removable_volumes()
    assert (found.name, found.is_fat32) == ("CARD", True)


def progress(service, root, title, position, finished=False):
    show, = service.library.shows()
    id = next(e.id for e in service.library.episodes(show.id) if e.title == title)
    (root / "podcasts/progress.json").write_text(json.dumps(
        {"version": 1, "episodes": {id: {"position_s": position, "finished": finished}}}))


def test_listening_during_downloads_is_respected(service, web, root):
    run(service)
    web.count = 5
    service.refresh(quiet)
    card, plan, _ = service.prepare(lambda text: progress(service, root, "Ep 2", 60))
    service.apply(card, plan, quiet)
    assert titles(root) == ["Ep 5", "Ep 4", "Ep 2"]


def test_pin_added_during_downloads_is_included(service, root):
    show, = service.library.shows()
    oldest = service.library.episodes(show.id)[-1]

    def pin(text):
        if not service.library.episode(oldest.id).pinned:
            service.library.toggle_pin(oldest.id)
    _, plan, _ = service.prepare(pin)
    assert len(plan.add) == 4 and plan.failed == []


def test_out_of_date_plan_is_not_applied(service, root):
    card, plan, _ = service.prepare(quiet)
    progress(service, root, "Ep 4", 5, finished=True)
    assert service.apply(card, plan, quiet) is False
    assert not (root / "podcasts/library.json").exists()


def ticked(service):
    return [e.title for _, e in service.desired()]


def by_title(service, title):
    show, = service.library.shows()
    return next(e.id for e in service.library.episodes(show.id) if e.title == title)


def test_ticking_and_unticking_change_only_that_episode(service):
    assert ticked(service) == ["Ep 4", "Ep 3", "Ep 2"]
    service.toggle_episode(by_title(service, "Ep 4"))
    assert ticked(service) == ["Ep 3", "Ep 2"]
    service.toggle_episode(by_title(service, "Ep 1"))
    assert ticked(service) == ["Ep 3", "Ep 2", "Ep 1"]
    service.toggle_episode(by_title(service, "Ep 4"))
    service.toggle_episode(by_title(service, "Ep 1"))
    assert ticked(service) == ["Ep 4", "Ep 3", "Ep 2"]


def test_finished_episode_can_be_ticked_again(service):
    id = by_title(service, "Ep 4")
    service.library.save_progress([(id, 1, True)])
    assert "Ep 4" not in ticked(service)
    service.toggle_episode(id)
    assert "Ep 4" in ticked(service)
    service.toggle_episode(id)
    assert "Ep 4" not in ticked(service)


def test_turning_a_show_off_keeps_choices(service):
    service.toggle_episode(by_title(service, "Ep 1"))
    show, = service.library.shows()
    service.library.toggle_show(show.id)
    assert ticked(service) == []
    service.library.toggle_show(show.id)
    assert len(ticked(service)) == 4


def test_contents_shows_the_next_sync(service):
    run(service)
    service.toggle_episode(by_title(service, "Ep 4"))
    service.toggle_episode(by_title(service, "Ep 1"))
    changes = {i.title: i.change for i in service.contents(service.views())}
    assert changes == {"Ep 4": "remove", "Ep 3": "keep", "Ep 2": "keep", "Ep 1": "add"}
    service.library.unsubscribe(service.library.shows()[0].id)
    assert [i.change for i in service.contents(service.views())] == ["remove"] * 3


def test_clearing_history_ignores_old_positions_until_the_player_agrees(service, root):
    run(service)
    progress(service, root, "Ep 4", 9, finished=True)
    run(service)
    assert "Ep 4" not in ticked(service)
    service.clear_progress()
    run(service)
    assert "Ep 4" in ticked(service)  # progress.json still says finished
    file = root / "podcasts/progress.json"
    file.write_text(json.dumps(json.loads(file.read_text()) | {"cleared": 1}))
    run(service)
    assert "Ep 4" not in ticked(service)


def test_sync_sends_settings(service, root):
    service.settings.change("brightness", 1)
    run(service)
    assert json.loads((root / "podcasts/settings.json").read_text())["settings"]["brightness"] == 100
    assert service.settings.sent


def test_reset_player(service, root):
    run(service)
    (root / "podcasts/Pod/mine.txt").write_text("keep")
    service.settings.change("brightness", 1)
    service.reset_player(service.connected_player(), quiet)
    assert list(Card(root).scan()) == [] and (root / "podcasts/Pod/mine.txt").exists()
    data = json.loads((root / "podcasts/settings.json").read_text())
    assert data["requests"] == {"pair_headphones": 0, "forget_headphones": 1, "clear_progress": 1}
    assert data["settings"]["brightness"] == 75
    assert len(service.library.shows()) == 1
    run(service)
    assert len(titles(root)) == 3

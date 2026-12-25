import json
import pkgutil

import pytest
from conftest import make_feed

from podsync import sync
from podsync.audio import Stopped
from podsync.card import Card, CardError


class World:
    def __init__(self, library, tmp_path, stop):
        self.library, self.stop, self.errors = library, stop, {}
        self.cache = tmp_path / "cache"
        self.cache.mkdir()
        root = tmp_path / "card"
        root.mkdir()
        self.card = Card(root)
        self.device = self.card.set_up()
        self.show = library.save_feed("https://secret/feed", make_feed("Show", "1", "2", "3"))

    @property
    def episodes(self):
        """Oldest first, so index 0 is episode "1"."""
        return self.library.episodes(self.show.id)[::-1]

    def cached(self, *indexes, size=1000):
        for i in indexes:
            (self.cache / f"{self.episodes[i].id}.mp3").write_bytes(bytes([i + 1]) * size)

    def plan(self, *indexes):
        desired = [(self.show, self.episodes[i]) for i in indexes]
        return sync.build_plan(self.library, self.card, self.device, desired, self.cache, self.errors)

    def sync(self, *indexes):
        plan = self.plan(*indexes)
        sync.apply_plan(self.library, self.card, plan, self.stop)
        return plan

    def path(self, i):
        return f"Show/{self.episodes[i].filename}"

    def files(self):
        return set(self.card.scan())

    def listed(self):
        data = json.loads((self.card.base / "library.json").read_text())
        return [e["path"] for s in data["shows"] for e in s["episodes"]]


@pytest.fixture
def world(library, tmp_path, stop):
    w = World(library, tmp_path, stop)
    w.cached(0, 1, 2)
    return w


def test_first_sync(world):
    plan = world.sync(0, 2)
    assert len(plan.add) == 2 and not plan.remove
    assert world.files() == {world.path(0), world.path(2)}
    data = json.loads((world.card.base / "library.json").read_text())
    assert data["version"] == 1
    show, = data["shows"]
    assert (show["id"], show["title"]) == (world.show.id, "Show")
    assert show["episodes"][0] == {
        "id": world.episodes[2].id, "title": "Title 3", "path": world.path(2),
        "published": "2026-01-01", "duration_s": 0, "size_bytes": 1000, "pinned": False}
    assert "secret" not in (world.card.base / "library.json").read_text()
    assert not list(world.card.base.rglob("*.part")) + list(world.card.base.rglob("*.tmp"))


def test_second_sync_changes_nothing_even_without_cache(world):
    world.sync(0, 1)
    for file in world.cache.iterdir():
        file.unlink()
    plan = world.plan(0, 1)
    assert (len(plan.keep), plan.add, plan.remove, plan.failed) == (2, [], {}, [])


def test_removal(world):
    world.sync(0, 1)
    world.sync(1)
    assert world.files() == {world.path(1)} and world.listed() == [world.path(1)]
    world.sync()
    assert not (world.card.base / "Show").exists() and world.listed() == []
    assert world.library.copies(world.device) == {}


def test_wrong_size_is_replaced(world):
    world.sync(0)
    (world.card.base / world.path(0)).write_bytes(b"short")
    plan = world.sync(0)
    assert len(plan.add) == 1 and plan.remove == {world.path(0): 5}
    assert world.card.size(world.path(0)) == 1000


def test_low_space_is_refused_before_any_change(world, monkeypatch):
    world.sync(0)
    monkeypatch.setattr(Card, "free", lambda self: sync.RESERVE + 999 - 1000)
    plan = world.plan(1)
    assert plan.shortfall == 1
    with pytest.raises(sync.SyncError, match="space"):
        sync.apply_plan(world.library, world.card, plan, world.stop)
    assert world.files() == {world.path(0)}


def test_removal_only_works_on_a_full_card(world, monkeypatch):
    world.sync(0)
    monkeypatch.setattr(Card, "free", lambda self: 0)
    world.sync()
    assert world.files() == set()


def test_failed_episode_is_reported_and_removals_continue(world):
    world.sync(0)
    (world.cache / f"{world.episodes[1].id}.mp3").unlink()
    world.errors[world.episodes[1].id] = "Server returned HTTP 404"
    plan = world.sync(1)
    assert [reason for _, reason in plan.failed] == ["Server returned HTTP 404"]
    assert world.files() == set()


class Unplugged(OSError):
    def __init__(self):
        super().__init__(5, "Input/output error")


@pytest.mark.parametrize("target,call", [
    ("podsync.card.os.replace", 1),   # first library.json
    ("podsync.library.Library.forget_copy", 1),   # file deleted, record not updated
    ("podsync.library.Library.record_copy", 1),
    ("podsync.sync.os.fsync", 1),
    ("podsync.sync.os.fsync", 2),
    ("podsync.sync.os.fsync", 3),
    ("podsync.sync.os.fsync", 4),
])
def test_interrupted_sync_recovers(world, monkeypatch, target, call):
    world.sync(0)
    calls = 0
    with monkeypatch.context() as patch:
        module, _, name = target.rpartition(".")
        original = getattr(pkgutil.resolve_name(module), name)

        def fail(*args, **kwargs):
            nonlocal calls
            calls += 1
            if calls == call:
                raise Unplugged
            return original(*args, **kwargs)
        patch.setattr(target, fail)
        with pytest.raises(sync.SyncError, match="interrupted"):
            world.sync(1, 2)
    # What the card lists must exist, whatever point it stopped at.
    assert set(world.listed()) <= world.files()
    world.sync(1, 2)
    assert world.files() == {world.path(1), world.path(2)} == set(world.listed())
    assert set(world.library.copies(world.device)) == world.files()
    assert world.card.partials() == []


def test_stop_then_resume(world):
    world.stop.set()
    with pytest.raises(Stopped):
        world.sync(0)
    assert world.files() == set() and world.card.partials()
    world.stop.clear()
    world.sync(0)
    assert world.files() == {world.path(0)} and not world.card.partials()


def test_unrelated_files_survive(world):
    base = world.card.base
    (base / "Show").mkdir()
    others = [world.card.root / "photo.jpg", base / "notes.txt", base / "Show" / "mine.mp3",
              base / "Show" / "mine [12345678].mp3", base / "Show" / "mine.part"]
    for file in others:
        file.write_text("keep")
    world.sync(0)
    world.sync()
    assert all(file.read_text() == "keep" for file in others)


def test_never_overwrites_a_file_it_does_not_own(world):
    (world.card.base / "Show").mkdir()
    file = world.card.base / world.path(0)
    file.write_text("mine")
    plan = world.sync(0)
    assert "same name" in plan.failed[0][1] and file.read_text() == "mine"


def test_adopted_files_are_matched_by_folder_and_short_id(world):
    (world.card.base / "show").mkdir()
    name = f"Old title [{world.episodes[0].id[:8]}].mp3"
    (world.card.base / "show" / name).write_bytes(b"x" * 10)
    (world.card.base / "show" / "Gone [00000000].mp3").write_bytes(b"x")
    for path, size in world.card.scan().items():
        world.library.record_copy(world.device, path, size)
    plan = world.sync(0)
    assert [e.path for e in plan.keep] == [f"show/{name}"] == world.listed()
    assert list(plan.remove) == ["show/Gone [00000000].mp3"]


def test_damaged_library_is_rebuilt(world):
    world.sync(0)
    (world.card.base / "library.json").write_text("{oops")
    world.sync(0)
    assert world.listed() == [world.path(0)]


def test_newer_library_is_left_alone(world):
    (world.card.base / "library.json").write_text('{"version": 2}')
    with pytest.raises(CardError, match="different version"):
        world.plan(0)
    assert (world.card.base / "library.json").read_text() == '{"version": 2}'


def test_set_up_is_stable(world):
    assert world.card.set_up() == world.device


@pytest.mark.parametrize("text", ["", "[]", '{"version": 1}', '{"version": 1, "device_id": 5}'])
def test_damaged_device_file(world, text):
    (world.card.base / "device.json").write_text(text)
    with pytest.raises(CardError, match="damaged"):
        world.card.set_up()


def test_progress_survives_a_power_cut_while_saving(tmp_path):
    card = Card(tmp_path)
    card.base.mkdir()
    entry = {"version": 1, "cleared": 0, "episodes": {"a": {"position_s": 5, "finished": False}}}
    (card.base / "progress.new").write_text(json.dumps(entry))
    assert card.progress() == ([("a", 5, False)], None)
    (card.base / "progress.new").write_text("{")
    assert card.progress() == ([], None)
    (card.base / "progress.new").write_text(json.dumps(entry))
    entry["episodes"]["a"]["position_s"] = 9
    (card.base / "progress.json").write_text(json.dumps(entry))
    assert card.progress() == ([("a", 9, False)], None)


def test_progress(world):
    assert world.card.progress() == ([], None)
    file = world.card.base / "progress.json"
    file.write_text(json.dumps({"version": 1, "episodes": {
        "a": {"position_s": 845, "finished": False}, "b": {"position_s": 1, "finished": True},
        "c": {"position_s": -1, "finished": False}, "d": "junk", "e": {"position_s": "9", "finished": False}}}))
    assert world.card.progress() == ([("a", 845, False), ("b", 1, True)], None)


@pytest.mark.parametrize("text", ["{bad", "[]", '{"version": 1, "episodes": []}', "\xff"])
def test_damaged_progress_is_ignored_and_kept(world, text):
    file = world.card.base / "progress.json"
    file.write_bytes(text.encode("latin-1"))
    entries, warning = world.card.progress()
    assert entries == [] and "damaged" in warning
    assert file.read_bytes() == text.encode("latin-1")


def test_plan_is_never_applied_to_another_card(world):
    world.sync(0)
    plan = world.plan(1)
    (world.card.base / "device.json").write_text('{"version": 1, "device_id": "other"}')
    before = {p: p.read_bytes() for p in world.card.root.rglob("*") if p.is_file()}
    with pytest.raises(sync.SyncError, match="disconnected"):
        sync.apply_plan(world.library, world.card, plan, world.stop)
    assert before == {p: p.read_bytes() for p in world.card.root.rglob("*") if p.is_file()}


def test_file_that_appears_after_planning_is_not_overwritten(world):
    plan = world.plan(0)
    (world.card.base / "Show").mkdir()
    (world.card.base / world.path(0)).write_text("mine")
    with pytest.raises(sync.SyncError, match="already named"):
        sync.apply_plan(world.library, world.card, plan, world.stop)
    assert (world.card.base / world.path(0)).read_text() == "mine"


@pytest.mark.parametrize("stage", ["Removing", "Copying"])
def test_volume_vanishing_mid_sync_keeps_ownership(world, stage):
    world.sync(0, 1)
    plan = world.plan(2)
    root, away = world.card.root, world.card.root.with_name("away")

    def unplug(text):
        if text.heading.startswith(stage) and root.exists():
            root.rename(away)
    with pytest.raises(sync.SyncError):
        sync.apply_plan(world.library, world.card, plan, world.stop, unplug)
    assert not root.exists()
    away.rename(root)
    assert world.files() <= set(world.library.copies(world.device))
    world.sync(2)
    assert world.files() == {world.path(2)} == set(world.listed())


def test_folder_case_never_causes_removal(world):
    world.sync(0)
    (world.card.base / "Show").rename(world.card.base / "tmp")
    (world.card.base / "tmp").rename(world.card.base / "show")
    for path, size in world.card.scan().items():
        world.library.record_copy(world.device, path, size)
    assert len(world.library.copies(world.device)) == 1
    plan = world.sync(0)
    assert plan.remove == {} and len(world.files()) == 1


def test_interrupted_copy_is_not_shown_as_on_the_player(world):
    world.stop.set()
    with pytest.raises(Stopped):
        world.sync(0)
    assert world.library.copied_paths() == set() and len(world.library.copies(world.device)) == 1

import json
import os
import pkgutil

import pytest
from test_sync import Unplugged, World

from podsync import book_files, sync
from podsync.audio import Stopped
from podsync.card import Card, CardError
from podsync.converter import Converter
from podsync.library import Library
from podsync.service import Service, make_client

SIZES = {"mp3": 80_000, "json": 90, "cover": 300}


class Shelf(World):
    """A card, one podcast with a wanted episode, and three converted books."""

    def __init__(self, library, tmp_path, stop, book):
        super().__init__(library, tmp_path, stop)
        self.cached(0)
        self.books = [book("Two", "Night Sky", "2"), book("Ten", "Night Sky", "10"), book("Apple")]
        for item in self.books:
            library.add_book(item)
            self.convert(item)

    def convert(self, book):
        for ending, path in book_files.cached(self.cache, book.id).items():
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"x" * SIZES[ending])

    def plan(self, *indexes):
        return sync.build_plan(self.library, self.card, self.device, [(self.show, self.episodes[0])], self.cache, {},
                               [self.books[i] for i in indexes])

    def expected(self, *indexes):
        return {self.path(0)} | {f"_books/{self.books[i].stem}.{ending}" for i in indexes for ending in SIZES}

    def listed_books(self):
        return json.loads((self.card.books / "books.json").read_text())["books"]


@pytest.fixture
def shelf(library, tmp_path, stop, book):
    return Shelf(library, tmp_path, stop, book)


def test_first_sync(shelf):
    plan = shelf.sync(0, 1, 2)
    assert len(plan.add_books) == 3 and shelf.files() == shelf.expected(0, 1, 2)
    assert [b["title"] for b in shelf.listed_books()] == ["Apple", "Two", "Ten"]
    two = shelf.books[0]
    assert shelf.listed_books()[1] == {
        "id": two.id, "title": "Two", "author": "A. Writer", "series": "Night Sky", "number": "2",
        "path": two.stem, "duration_s": 10, "size_bytes": 80_000, "mark": 0, "position_s": 0,
        "finished": False}
    data = json.loads((shelf.card.books / "books.json").read_text())
    assert (data["version"], data["cleared"]) == (1, 0)


def test_second_sync_changes_nothing_even_without_cache(shelf):
    shelf.sync(0, 1)
    book_files.prune(shelf.cache, set())
    plan = shelf.sync(0, 1)
    assert (len(plan.keep_books), plan.add_books, plan.late_books, plan.remove) == (2, [], [], {})
    assert shelf.files() == shelf.expected(0, 1)


def test_removal(shelf):
    shelf.sync(0, 1)
    shelf.sync(1)
    assert shelf.files() == shelf.expected(1) and len(shelf.listed_books()) == 1
    shelf.sync()
    assert shelf.files() == shelf.expected() and shelf.listed_books() == []
    assert [f.name for f in shelf.card.books.iterdir()] == ["books.json"]


@pytest.mark.parametrize("ending", SIZES)
def test_one_bad_file_is_replaced_alone(shelf, ending):
    shelf.sync(0)
    path = f"_books/{shelf.books[0].stem}.{ending}"
    shelf.card.file(path).write_bytes(b"short")
    plan = shelf.plan(0)
    assert list(plan.add_books[0].sources) == [path]
    shelf.sync(0)
    assert shelf.card.size(path) == SIZES[ending]
    # Without a converted copy the rest stays, but the book is not offered
    shelf.card.file(path).unlink()
    book_files.prune(shelf.cache, set())
    plan = shelf.sync(0)
    assert [reason for _, reason in plan.late_books] == ["Still being converted"] and plan.remove == {}
    assert shelf.files() == shelf.expected(0) - {path} and shelf.listed_books() == []


def test_late_books_hold_nothing_up(shelf):
    late = shelf.books[1]
    book_files.cached(shelf.cache, late.id)["cover"].unlink()
    plan = shelf.sync(0, 1)
    assert [b.title for b, _ in plan.late_books] == ["Ten"] and shelf.files() == shelf.expected(0)


def test_low_space_counts_books(shelf, monkeypatch):
    monkeypatch.setattr(Card, "free", lambda self: sync.RESERVE + 1000 + 80_390 - 1)
    plan = shelf.plan(0)
    assert plan.shortfall == 1
    with pytest.raises(sync.SyncError, match="space"):
        sync.apply_plan(shelf.library, shelf.card, plan, shelf.stop)
    assert shelf.files() == set()


def test_unrelated_files_survive(shelf):
    folder = shelf.card.books
    folder.mkdir()
    mine = [folder / "notes.txt", folder / "Mine [0123abcd].txt", folder / "Mine [0123abcd].mp3",
            folder / f"{shelf.books[0].stem}.cover"]
    for path in mine:
        path.write_text("mine")
    plan = shelf.sync(0, 1)
    assert [reason for _, reason in plan.late_books] == ["Another file on the card has the same name"]
    shelf.sync()
    assert all(path.read_text() == "mine" for path in mine)


@pytest.mark.parametrize("target", ["podsync.card.os.replace", "podsync.library.Library.forget_copy",
                                    "podsync.library.Library.record_copy", "podsync.sync.os.fsync"])
def test_interrupted_anywhere_recovers(shelf, monkeypatch, target):
    module, _, name = target.rpartition(".")
    original = getattr(pkgutil.resolve_name(module), name)
    for fail_at in range(1, 100):
        shelf.sync(0)
        calls = 0

        def fail(*args, **kwargs):
            nonlocal calls
            calls += 1
            if calls == fail_at:
                raise Unplugged
            return original(*args, **kwargs)
        with monkeypatch.context() as patch:
            patch.setattr(target, fail)
            try:
                shelf.sync(1, 2)
                break
            except sync.SyncError:
                pass
        for item in shelf.listed_books():  # what the card lists must be whole
            assert {f"_books/{item['path']}.{ending}" for ending in SIZES} <= shelf.files()
        shelf.sync(1, 2)
        assert shelf.files() == shelf.expected(1, 2) == set(shelf.library.copies(shelf.device))
        assert shelf.card.partials() == [] and len(shelf.listed_books()) == 2
    assert fail_at > 3


def test_stopped_copy_is_cleaned_up(shelf):
    shelf.stop.set()
    with pytest.raises(Stopped):
        shelf.sync(0)
    shelf.stop.clear()
    shelf.sync(0)
    assert shelf.files() == shelf.expected(0) and not list(shelf.card.root.rglob("*.part"))


def test_leftover_part_does_not_use_up_the_space(shelf, monkeypatch):
    folder = shelf.card.books
    folder.mkdir()
    (folder / f"{shelf.books[0].stem}.mp3.part").write_bytes(b"x" * 70_000)
    monkeypatch.setattr(Card, "free", lambda self: sync.RESERVE + 1000 + 80_390 - 70_000)
    assert shelf.plan(0).shortfall == 0
    shelf.sync(0)
    assert shelf.files() == shelf.expected(0)


def test_newer_books_file_is_refused(shelf):
    shelf.card.books.mkdir()
    (shelf.card.books / "books.json").write_text('{"version": 2}')
    with pytest.raises(CardError, match="different version"):
        shelf.plan(0)
    (shelf.card.books / "books.json").write_text("{")
    shelf.sync(0)
    assert len(shelf.listed_books()) == 1


def to_first_layout(shelf):
    """Books used to be inside the podcasts folder."""
    old = shelf.card.base / "_books"
    shelf.card.books.rename(old)
    (old / "books.json").rename(shelf.card.base / "books.json")
    shelf.card.base.rename(shelf.card.root / "tmp")
    (shelf.card.root / "tmp").rename(shelf.card.root / "podcasts")
    return old


def test_first_layout_is_tidied_without_copying(shelf, monkeypatch):
    shelf.sync(0, 1, 2)
    old = to_first_layout(shelf)
    (old / f"{shelf.books[0].stem}.mp3.part").write_text("half")
    plan = shelf.plan(0, 1, 2)
    assert (len(plan.keep_books), plan.add_books, plan.remove) == (3, [], {})  # found where they are
    with monkeypatch.context() as patch:
        patch.setattr(sync, "_copy", None)  # moving is enough
        shelf.sync(0, 1, 2)
    assert sorted(os.listdir(shelf.card.root)) == ["Books", "Podcasts"] and not old.exists()
    assert shelf.files() == shelf.expected(0, 1, 2) and len(shelf.listed_books()) == 3
    assert not (shelf.card.base / "books.json").exists()

    old = to_first_layout(shelf)
    (old / "notes.txt").write_text("mine")
    shelf.sync(1)  # removing while moving; and what is not ours stays
    assert shelf.files() == shelf.expected(1) and os.listdir(old) == ["notes.txt"]


def test_tidying_interrupted_anywhere_recovers(shelf, monkeypatch):
    real = os.rename
    for fail_at in range(1, 20):
        shelf.sync(0, 1)
        to_first_layout(shelf)
        calls = 0

        def fail(*args):
            nonlocal calls
            calls += 1
            if calls == fail_at:
                raise Unplugged
            real(*args)
        with monkeypatch.context() as patch:
            patch.setattr("podsync.card.os.rename", fail)
            try:
                shelf.sync(0, 1)
                break
            except sync.SyncError:
                pass
        with monkeypatch.context() as patch:
            patch.setattr(sync, "_copy", None)
            shelf.sync(0, 1)
        assert shelf.files() == shelf.expected(0, 1) and len(shelf.listed_books()) == 2
        assert sorted(os.listdir(shelf.card.root)) == ["Books", "Podcasts"]
    assert fail_at > 6


def test_podcast_named_like_the_books_folder(library):
    from conftest import make_feed
    show = library.save_feed("https://x/f", make_feed("_Books"))
    assert show.folder == f"_Books [{show.id[:8]}]"


# Places


@pytest.fixture
def service(shelf, tmp_path):
    s = Service(shelf.library, make_client(), shelf.cache, shelf.card.root)
    shelf.library.want_books([b.id for b in shelf.books[:2]], True)
    shelf.library.unsubscribe(shelf.show.id)
    yield s
    s.close()


def play(shelf, cleared=0, **places):
    """What the player writes: places as title=(mark, position, finished)."""
    ids = {b.title: b.id for b in shelf.books}
    (shelf.card.base / "progress.json").write_text(json.dumps({"version": 1, "cleared": cleared, "episodes": {},
        "books": {ids[t]: dict(zip(("mark", "position_s", "finished"), v)) for t, v in places.items()}}))


def full_sync(service):
    card, plan, _ = service.prepare(lambda text: None)
    assert service.apply(card, plan, lambda text: None)


def place(shelf, title):
    book = next(b for b in shelf.library.books() if b.title == title)
    return book.mark, book.position_s, book.finished


def on_card(shelf, title):
    book = next(b for b in shelf.listed_books() if b["title"] == title)
    return book["mark"], book["position_s"], book["finished"]


def test_places_go_both_ways(service, shelf):
    full_sync(service)
    play(shelf, Two=(0, 5000, False), Ten=(0, 0, True))
    full_sync(service)
    assert place(shelf, "Two") == on_card(shelf, "Two") == (0, 5000, False)
    assert place(shelf, "Ten") == (0, 0, True)
    play(shelf, Two=(0, 5000, False), Ten=(0, 60, False))  # the finished one was started again
    full_sync(service)
    assert place(shelf, "Ten") == (0, 60, False)
    # A change made here beats the player's older place, until the player follows
    service.library.finish_book(shelf.books[0].id, True)
    full_sync(service)
    assert place(shelf, "Two") == on_card(shelf, "Two") == (1, 0, True)
    play(shelf, Two=(1, 30, False))
    full_sync(service)
    assert place(shelf, "Two") == (1, 30, False)


def test_place_survives_leaving_the_card(service, shelf):
    full_sync(service)
    play(shelf, Two=(0, 700, False))
    service.library.want_books([shelf.books[0].id], False)
    full_sync(service)
    play(shelf)
    service.library.want_books([shelf.books[0].id], True)
    shelf.convert(shelf.books[0])
    full_sync(service)
    assert on_card(shelf, "Two") == (0, 700, False)


def test_removing_everything_keeps_places(service, shelf):
    full_sync(service)
    play(shelf, Two=(0, 700, False))
    assert service.remove_all(shelf.card, lambda text: None) == 2
    assert place(shelf, "Two") == (0, 700, False) and shelf.listed_books() == []


def test_clearing(service, shelf):
    full_sync(service)
    play(shelf, Two=(0, 700, False))
    full_sync(service)
    service.clear_progress()
    full_sync(service)  # the player has not acted on it yet, so its places are old
    assert place(shelf, "Two") == on_card(shelf, "Two") == (0, 0, False)
    assert json.loads((shelf.card.books / "books.json").read_text())["cleared"] == 1


def test_lost_library_takes_over_marks(service, shelf, tmp_path):
    full_sync(service)
    play(shelf, Two=(3, 700, False))
    library = Library(tmp_path / "new.db")
    again = Service(library, make_client(), tmp_path / "cache2")
    again.adopt(shelf.card.root)
    again.player_path = shelf.card.root
    assert set(library.copies(shelf.device)) == shelf.files() and len(shelf.files()) == 6
    library.add_book(shelf.books[0])
    library.want_books([shelf.books[0].id], True)
    full_sync(again)
    again.close()
    assert (library.book(shelf.books[0].id).mark, on_card(shelf, "Two")) == (3, (3, 700, False))
    assert len(shelf.files()) == 3  # the book that is not in the new library went


def test_places_wait_for_books_not_imported_yet(service, shelf, tmp_path):
    full_sync(service)
    play(shelf, Two=(2, 77, False))
    library = Library(tmp_path / "new.db")
    again = Service(library, make_client(), tmp_path / "cache2")
    again.adopt(shelf.card.root)
    again.player_path = shelf.card.root
    full_sync(again)
    again.close()
    play(shelf)  # the player drops places in books it no longer has
    library.add_book(shelf.books[0])
    after, = library.books()
    assert (after.mark, after.position_s) == (2, 77)
    library.save_book_places([(after.id, 2, 99, False)])
    library.remove_book(after.id)
    library.save_book_places([(after.id, 1, 5, False)])  # older
    library.add_book(shelf.books[0])
    assert library.books()[0].position_s == 99
    library.remove_book(after.id)
    library.clear_progress()
    library.add_book(shelf.books[0])
    assert (library.books()[0].mark, library.books()[0].position_s) == (2, 0)


@pytest.mark.parametrize("entry", [5, {"mark": True, "position_s": 1, "finished": False},
                                   {"position_s": 1, "finished": False}, {"mark": 0, "position_s": -1, "finished": False}])
def test_odd_places_are_ignored(shelf, entry):
    (shelf.card.base / "progress.json").write_text(json.dumps({"version": 1, "books": {"a": entry}}))
    assert shelf.card.book_places() == []


def test_contents(service, shelf):
    changes = lambda: [(i.change, i.title) for i in service.contents(service.views())]
    assert changes() == [("add", "Two"), ("add", "Ten")]
    full_sync(service)
    service.library.want_books([shelf.books[0].id], False)
    assert changes() == [("remove", "Two"), ("keep", "Ten")]
    service.library.remove_book(shelf.books[0].id)
    assert changes() == [("keep", "Ten"), ("remove", f"{shelf.books[0].stem}.mp3")]


def test_books_missing_from_this_player_are_converted(service, shelf, monkeypatch):
    full_sync(service)
    asked = []
    monkeypatch.setattr(Converter, "missing_from_player", lambda self, ids: asked.append(ids))
    book_files.prune(shelf.cache, set())
    for path in (shelf.card.books).glob("Two*"):
        path.unlink()
    service.prepare(lambda text: None)
    assert asked == [{shelf.books[0].id}]

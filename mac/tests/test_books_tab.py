import shlex
from dataclasses import replace

import pytest
from test_tui import message, until

from podsync.__main__ import lock
from podsync.books_tab import name_text, state_text
from podsync.dialogs import BookPathScreen, ConfirmScreen, EditBookScreen, PickScreen, typed_path
from podsync.service import Service, make_client
from podsync.tui import PodsyncApp


@pytest.fixture
def app(library, tmp_path):
    root = tmp_path / "player"
    root.mkdir()
    return PodsyncApp(Service(library, make_client(), tmp_path / "cache", root))


@pytest.fixture
def stocked(app, library, book):
    for item in (book("Two", "Night Sky", "2"), book("Ten", "Night Sky", "10"), book("Alone [x]")):
        library.add_book(item)
    return app


def rows(table, column):
    return [str(table.get_row_at(i)[column]) for i in range(table.row_count)]


def ticks(app):
    return "".join("x" if t == "[x]" else "." for t in rows(app.books.table, 0))


async def test_import(app, library, make_book, tmp_path):
    make_book("a.m4b", title="Two", album="Night Sky, Book 2")
    make_book("b.m4b", title="One", album="Night Sky, Book 1")
    (tmp_path / "books/bad.m4b").touch()
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        assert app.focused is app.books.shelves
        await pilot.press("a")
        assert isinstance(app.screen, BookPathScreen)
        app.screen.query_one("Input").value = "/nowhere"
        await pilot.press("enter")
        assert isinstance(app.screen, BookPathScreen)
        app.screen.query_one("Input").value = str(tmp_path / "books")
        await pilot.press("enter")
        await until(pilot, lambda: isinstance(app.screen, PickScreen))
        assert "bad.m4b: could not be read" in app.screen.note
        await pilot.press("i")
        await until(pilot, lambda: app.books.table.row_count == 2)
        assert rows(app.books.table, 5) == ["One", "Two"] and rows(app.books.shelves, 2) == ["All books", "Night Sky"]
        assert ticks(app) == ".."
        await pilot.press("a")
        assert app.screen.query_one("Input").value == str(tmp_path / "books")
        await pilot.press("enter")
        await until(pilot, lambda: message(app).startswith("No new books found. Already here: 2"))


async def test_ticking_books_and_series(stocked, library):
    app = stocked
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        assert rows(app.books.table, 5) == ["Alone [x]", "Two", "Ten"]
        assert rows(app.books.shelves, 2) == ["All books", "Night Sky", "Not in a series"]
        await pilot.press("down", "space")
        assert ticks(app) == "xx" and rows(app.books.shelves, 0) == ["[ ]", "[x]", "[ ]"]
        await pilot.press("tab", "space")
        assert ticks(app) == ".x"
        await pilot.press("shift+tab", "space")
        assert ticks(app) == "xx"
        await pilot.press("space", "up")
        assert ticks(app) == "..."
        assert library.shows() == [] and app.tab == "books-tab"


async def test_edit(stocked, library):
    app = stocked
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("e")
        assert not app.dialog_open()  # no book is chosen on this side
        await pilot.press("tab", "e")
        assert isinstance(app.screen, EditBookScreen)
        number = app.screen.query_one("#edit-number")
        number.value = "x"
        await pilot.press("enter")
        complaint = lambda: str(app.screen.query_one("#edit-message").render())
        assert complaint().startswith("The number must be")
        number.value = "3"
        await pilot.press("enter")
        assert complaint() == "A numbered book needs a series"
        app.screen.query_one("#edit-series").value = "night sky"
        await pilot.press("enter")
        await pilot.pause()
        assert rows(app.books.table, 5) == ["Two", "Alone [x]", "Ten"]
        assert app.books.selected().title == "Alone [x]"


async def test_finish_and_remove(stocked, library):
    app = stocked
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("tab", "f")
        assert rows(app.books.table, 4) == ["✓ finished", "new", "new"]
        await pilot.press("f")
        assert rows(app.books.table, 4) == ["new"] * 3
        await pilot.press("u")
        assert isinstance(app.screen, ConfirmScreen)
        await pilot.press("n")
        assert app.books.table.row_count == 3
        await pilot.press("u", "y")
        await pilot.pause()
        assert rows(app.books.table, 5) == ["Two", "Ten"]


async def test_filter(stocked):
    app = stocked
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("slash", *"alo", "enter")
        assert rows(app.books.table, 5) == ["Alone [x]"] and app.focused is app.books.table
        await pilot.press("escape")
        await pilot.pause()
        assert app.books.table.row_count == 3


async def test_fits_a_small_terminal(stocked):
    app = stocked
    async with app.run_test(size=(80, 24)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("tab", "e")
        await pilot.pause()
        assert app.screen.query_one(".dialog").region.bottom <= 24


async def test_convert_and_sync(app, library, make_book, tmp_path):
    make_book("a.m4b", title="Two", album="Night Sky, Book 2")
    make_book("b.m4b", title="Gone", album="Night Sky, Book 3")
    app.service.add_books(app.service.find_books(tmp_path / "books", lambda text: None).new)
    (tmp_path / "books/b.m4b").unlink()
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("space")
        await until(pilot, lambda: rows(app.books.table, 4)
                    == ["new, to add", "! The original file has moved. Import it again."])
        await until(pilot, lambda: message(app))
        await pilot.press("s")
        await until(pilot, lambda: isinstance(app.screen, ConfirmScreen))
        assert "+ Book: Two" in app.screen.text and "! Not this time: Gone: The original file" in app.screen.text
        await pilot.press("y")
        await until(pilot, lambda: message(app) == "Synced.")
        assert rows(app.books.table, 4)[0] == "new, on player"
        await pilot.press("3")
        await pilot.pause()
        assert rows(app.contents, 0) == ["stays", "+ add"] and rows(app.contents, 3) == ["Two", "Gone"]


async def test_importing_a_moved_book_converts_it(app, library, make_book, tmp_path):
    path = make_book("a.m4b", title="Two")
    app.service.add_books(app.service.find_books(path, lambda text: None).new)
    path.rename(tmp_path / "b.m4b")
    async with app.run_test(size=(140, 40)) as pilot:
        await pilot.press("2")
        await pilot.pause()
        await pilot.press("space")
        await until(pilot, lambda: rows(app.books.table, 4)[0].startswith("! The original file has moved"))
        await pilot.press("a")
        app.screen.query_one("Input").value = str(tmp_path / "b.m4b")
        await pilot.press("enter")
        await until(pilot, lambda: rows(app.books.table, 4) == ["new, to add"])


def test_only_one_copy_runs(tmp_path):
    first = lock(tmp_path / "data")
    assert first and lock(tmp_path / "data") is None
    first.close()
    lock(tmp_path / "data").close()


def test_states(book):
    shelf = replace(book("A", seconds=1000), wanted=True, position_s=421)
    assert state_text(shelf, False, 12, False) == "▶ 42%, converting 12%"
    assert state_text(shelf, False, None, False) == "▶ 42%, to convert"
    assert state_text(replace(shelf, wanted=False), True, None, True) == "▶ 42%, on player, to remove"
    assert state_text(replace(shelf, wanted=False), False, None, True) == "▶ 42%"
    assert state_text(replace(shelf, error="Bad"), True, None, False) == "▶ 42%, on player"


def test_paths(tmp_path, monkeypatch):
    folder = tmp_path / "Carl's (Book 2) {x}"
    folder.mkdir()
    monkeypatch.setenv("HOME", str(tmp_path))
    text = str(folder)
    escaped = text.replace(" ", "\\ ").replace("'", "\\'").replace("(", "\\(").replace(")", "\\)")
    for typed in (text, f" {text} ", shlex.quote(text), escaped, "~/Carl's (Book 2) {x}"):
        assert typed_path(typed) == folder, typed
    assert typed_path("") is None and typed_path("/nowhere") is None


def test_name(book):
    assert name_text(book("Two", "S", "2")) == "S 2 - Two" and name_text(book("Two")) == "Two"

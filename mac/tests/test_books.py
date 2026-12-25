import pytest

from podsync import books, m4b
from podsync.audio import Stopped
from podsync.library import Library
from podsync.m4b import BookError


def quiet(text):
    pass


def find(path, library, stop):
    return books.find(path, library, stop, quiet)


def test_searches_folders(make_book, tmp_path, library, stop):
    root = tmp_path / "books"
    make_book("b.M4B", title="Two", album="S, Book 2")
    make_book("a.m4b", title="Ten", album="S, Book 10", folder=root / "x/y")
    make_book("c.m4b", title="Hidden", folder=root / ".trash")
    make_book("._d.m4b", title="Hidden too")
    copy = make_book("e.m4b", title="Two", album="S, Book 2", folder=root / "z")
    (root / "link.m4b").symlink_to(copy)
    (root / "notes.txt").touch()
    (root / "bad.m4b").write_bytes(b"nothing")
    messages = []
    found = books.find(root, library, stop, messages.append)
    assert [b.title for b in found.new] == ["Two", "Ten"]
    assert (found.known, found.copies) == (0, 1)
    assert found.unreadable == [("bad.m4b", "could not be read")]
    assert messages[0].startswith("Reading 1 of 4")


def test_known_books(make_book, tmp_path, library, stop):
    path = make_book("a.m4b", title="One")
    first, = find(path, library, stop).new
    library.add_book(first)
    make_book("spare.m4b", title="One", folder=tmp_path / "other")
    found = find(tmp_path / "other", library, stop)
    assert (found.new, found.known) == ([], 1)
    assert library.book(first.id).file == str(path)
    path.unlink()
    find(tmp_path / "other", library, stop)
    assert library.book(first.id).file == str(tmp_path / "other/spare.m4b")


def test_refuses(tmp_path, library, stop):
    (tmp_path / "a.mp3").touch()
    with pytest.raises(BookError, match="Only .m4b"):
        find(tmp_path / "a.mp3", library, stop)
    with pytest.raises(BookError, match="No such file"):
        find(tmp_path / "nowhere", library, stop)


def test_stop(make_book, library, stop):
    path = make_book("a.m4b")
    stop.set()
    with pytest.raises(Stopped):
        find(path, library, stop)


def test_order(book):
    shelf = [book("Zebra"), book("Later", "night sky", "10"), book("Extra", "Night Sky"), book("Apple"),
             book("Early", "Night Sky", "2"), book("Between", "Night Sky", "2.5")]
    assert [b.title for b in sorted(shelf, key=books.order)] == ["Apple", "Early", "Between", "Later", "Extra", "Zebra"]
    assert books.series_names(shelf) == ["Night Sky"]
    assert len(books.in_series(shelf, "NIGHT SKY")) == 4


# Storing them


def test_edits_and_marks(library, book):
    library.add_book(book("One", "S", "1"))
    id = book("One", "S", "1").id
    assert library.book(id) == book("One", "S", "1")
    library.edit_book(id, "New", "A", "N", None, None)
    library.want_books([id], True)
    library._run("UPDATE books SET position_s = 500")
    library.finish_book(id, True)
    after = library.book(id)
    assert (after.title, after.series, after.wanted, after.finished, after.position_s, after.mark) \
        == ("New", None, True, True, 0, 1)
    assert after.stem == book("One").stem
    library.add_book(book("One", "S", "1"))  # importing again changes none of that
    assert library.book(id).title == "New"
    library.finish_book(id, False)
    assert (library.book(id).finished, library.book(id).mark) == (False, 2)
    library.remove_book(id)
    assert library.books() == []


def test_clearing_history_covers_books(library, book):
    library.add_book(book("One"))
    library._run("UPDATE books SET position_s = 9, finished = 1")
    library.clear_progress()
    after, = library.books()
    assert (after.position_s, after.finished) == (0, False)


def test_books_are_added_to_an_existing_database(tmp_path, book):
    path = tmp_path / "library.db"
    old = Library(path)
    old.set_meta("refreshed", "yesterday")
    old._run("DROP TABLE books")
    old.close()
    library = Library(path)
    library.add_book(book("One"))
    assert library.get_meta("refreshed") == "yesterday" and len(library.books()) == 1


def test_id_is_stable():
    from podsync.naming import book_id
    assert book_id("Edges", "A. Writer", 3600) == "e89106b46ca91727"  # the card holds these

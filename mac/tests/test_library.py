import sqlite3

import pytest

from podsync.feeds import Feed, FeedItem
from podsync.library import Library


@pytest.fixture
def library():
    return Library(":memory:")


def feed(title="Show", *names):
    return Feed(title, [FeedItem(n, f"Title {n}", f"https://x/{n}.mp3", "2026-01-01", i)
                        for i, n in enumerate(names)])


def test_episodes_are_newest_first(library):
    show = library.save_feed("https://a", feed("Show", "old", "new"))
    assert [e.title for e in library.episodes(show.id)] == ["Title new", "Title old"]


def test_folder_collision_ignores_case(library):
    assert library.save_feed("https://a", feed("My Show")).folder == "My Show"
    second = library.save_feed("https://b", feed("MY SHOW"))
    assert second.folder == f"MY SHOW [{second.id[:8]}]"


def test_refresh_keeps_names_and_state(library):
    show = library.save_feed("https://a", feed("Show", "1"))
    before = library.episodes(show.id)[0]
    library.toggle_pin(before.id)
    library.change_keep(show.id, 2)
    renamed = Feed("New name", [FeedItem("1", "New title", "https://x/moved.mp3", "2026-02-02", 9)])
    show = library.save_feed("https://a", renamed)
    after = library.episodes(show.id)[0]
    assert (show.title, show.folder, show.keep) == ("New name", "Show", 5)
    assert (after.title, after.url) == ("New title", "https://x/moved.mp3")
    assert after.filename == before.filename and after.pinned


def test_episodes_dropped_from_feed_are_kept(library):
    show = library.save_feed("https://a", feed("Show", "1", "2"))
    library.save_feed("https://a", feed("Show", "2"))
    assert len(library.episodes(show.id)) == 2


def test_pin_clears_skip(library):
    show = library.save_feed("https://a", feed("Show", "1"))
    get = lambda: library.episodes(show.id)[0]
    library.set_choice(get().id, skipped=True)
    library.toggle_pin(get().id)
    assert get().pinned and not get().skipped
    library.toggle_pin(get().id)
    assert not get().pinned


def test_finished_is_permanent(library):
    show = library.save_feed("https://a", feed("Show", "1"))
    id = library.episodes(show.id)[0].id
    library.save_progress([(id, 50, True), ("unknown", 1, False)])
    library.save_progress([(id, 10, False)])
    assert library.episode(id).finished


def test_keep_has_limits(library):
    show = library.save_feed("https://a", feed())
    library.change_keep(show.id, -10)
    assert library.show(show.id).keep == 0
    library.change_keep(show.id, 1000)
    assert library.show(show.id).keep == 50


def test_unsubscribe_keeps_copy_records(library):
    show = library.save_feed("https://a", feed("Show", "1"))
    id = library.episodes(show.id)[0].id
    library.record_copy("dev", "Show/x.mp3", 5)
    library.unsubscribe(show.id)
    assert library.shows() == [] and library.episode(id) is None
    assert library.copies("dev") == {"Show/x.mp3": 5}


def test_data_survives_reopening(tmp_path):
    path = tmp_path / "sub" / "library.db"
    first = Library(path)
    first.save_feed("https://a", feed("Show", "1"))
    first.close()
    assert [s.title for s in Library(path).shows()] == ["Show"]


def test_old_copy_records_are_migrated(tmp_path):
    path = tmp_path / "old.db"
    db = sqlite3.connect(path)
    db.execute("CREATE TABLE copies (device_id TEXT NOT NULL, path TEXT NOT NULL, size INTEGER NOT NULL,"
               " PRIMARY KEY (device_id, path))")
    db.execute("INSERT INTO copies VALUES ('d', 'Show/a.mp3', 5), ('d', 'show/a.mp3', 5)")
    db.commit()
    db.close()
    Library(path).close()
    library = Library(path)
    assert len(library.copies("d")) == 1 and len(library.copied_paths()) == 1


def test_columns_are_added_to_an_old_database(tmp_path):
    path = tmp_path / "v1.db"
    library = Library(path)
    show = library.save_feed("https://a", feed("Show", "1"))
    library.close()
    db = sqlite3.connect(path)
    db.execute("ALTER TABLE shows DROP COLUMN enabled")
    db.execute("ALTER TABLE episodes DROP COLUMN added")
    db.execute("PRAGMA user_version = 1")
    db.commit()
    db.close()
    library = Library(path)
    assert library.show(show.id).enabled is True and library.episodes(show.id)[0].added is False

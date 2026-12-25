import subprocess

import pytest

from podsync import m4b
from podsync.m4b import BookError, guess_series
from podsync.models import Chapter

DCC = "Dungeon Crawler Carl"


@pytest.mark.parametrize("tags, folder, expected", [
    # As found in the user's files
    ({"title": DCC, "album": f"{DCC} (Unabridged)", "series": DCC, "part": "1"}, "", (DCC, "1")),
    ({"title": "Carl's Doomsday Scenario", "album": f"{DCC}, Book 2 - Carl's Doomsday Scenario"}, "", (DCC, "2")),
    ({"title": "The Gate of the Feral Gods", "album": f"The Gate of the Feral Gods: {DCC}, Book 4"}, "", (DCC, "4")),
    ({"title": "The Eye of the Bedlam Bride", "sort_album": f"{DCC} 6 - The Eye of the Bedlam Bride"}, "", (DCC, "6")),
    ({"title": f"The Butcher's Masquerade: {DCC}, Book 5", "album": f"The Butcher's Masquerade: {DCC}, Book 5"},
     "", (DCC, "5")),
    ({"title": "This Inevitable Ruin", "subtitle": f"{DCC}, Book 7"}, "", (DCC, "7")),
    ({"title": "A Parade of Horribles", "album": f"A Parade of Horribles: {DCC}, Book 8"}, "", (DCC, "8")),
    # Other habits
    ({"title": DCC, "album": f"{DCC}, Book 1"}, "", (DCC, "1")),
    ({"title": "Edges (Night Sky, Book 3)"}, "", ("Night Sky", "3")),
    ({"title": "Edges: Night Sky, Book 3"}, "", ("Night Sky", "3")),
    ({"title": "Edges", "album": "Edges (Night Sky Book 03)"}, "", ("Night Sky", "3")),
    ({"title": "Edges", "series": "Night Sky", "series-part": "1.50"}, "", ("Night Sky", "1.5")),
    ({"title": "Edges", "series": "Night Sky"}, "Book 4 - Edges", ("Night Sky", "4")),
    ({"title": "Edges", "series": "Night Sky", "album": "Another, Book 9"}, "", ("Night Sky", None)),
    ({"title": "Edges", "series": "Night Sky"}, "Audio", ("Night Sky", None)),
    ({"title": "Edges", "album": "Edges"}, "Book 4 - Edges", (None, None)),
    ({"title": "The Notebook 2"}, "", (None, None)),
    ({"title": "Book 1"}, "", (None, None)),
    ({"title": "Catch-22", "album": "Catch-22"}, "", (None, None)),
])
def test_series(tags, folder, expected):
    assert guess_series(tags, tags["title"], folder) == expected


@pytest.mark.parametrize("title, expected", [
    (f"The Butcher's Masquerade: {DCC}, Book 5", "The Butcher's Masquerade"),
    (f"The Butcher's Masquerade ({DCC} Book 05)", "The Butcher's Masquerade"),
    (f"{DCC}, Book 5 - The Butcher's Masquerade", "The Butcher's Masquerade"),
    (f"{DCC}, Book 5", f"{DCC}, Book 5"),
    (f"{DCC}, Book 50", f"{DCC}, Book 50"),
    (DCC, DCC),
])
def test_short_titles(title, expected):
    assert m4b.shorten_title(title, DCC, "5") == expected
    assert m4b.shorten_title(title, None, None) == title


def test_reads_a_book(make_book):
    book = m4b.read(make_book("a.m4b", title="Edges", artist="Someone Else", album_artist="A. Writer",
                              composer="B. Reader", album="Night Sky, Book 3 - Edges",
                              chapters=[("Opening", 0), ("002", 700), ("", 1500)]))
    assert (book.title, book.author, book.narrator) == ("Edges", "A. Writer", "B. Reader")
    assert (book.series, book.number, book.duration_s) == ("Night Sky", "3", 2)
    assert book.chapters == (Chapter("Opening", 0), Chapter("Chapter 2", 700), Chapter("Chapter 3", 1500))
    assert book.stem == f"Edges [{book.id[:8]}]" and len(book.id) == 16


def test_reads_a_book_that_says_nothing(make_book):
    book = m4b.read(make_book("Some Book.m4b"))
    assert (book.title, book.author, book.series, book.number) == ("Some Book", "", None, None)
    assert book.chapters == (Chapter("Part 1", 0),)


def test_long_books_without_chapters_get_parts():
    parts = m4b._chapters([], 3_600_001)
    assert [(p.title, p.start_ms) for p in parts] == [("Part 1", 0), ("Part 2", 1_800_000), ("Part 3", 3_600_000)]


def test_control_characters_are_removed(make_book):
    assert m4b.read(make_book("a.m4b", title="A\x1b[31mB")).title == "A [31mB"


def test_unreadable(tmp_path):
    (tmp_path / "bad.m4b").write_bytes(b"not audio")
    for name in ("bad.m4b", "missing.m4b"):
        with pytest.raises(BookError, match="could not be read"):
            m4b.read(tmp_path / name)


def test_playlists_open_nothing(tmp_path):
    (tmp_path / "a.m4b").write_bytes(b"#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nhttp://127.0.0.1:9/x.ts\n#EXT-X-ENDLIST\n")
    with pytest.raises(BookError):
        m4b.read(tmp_path / "a.m4b")


def test_picture_only(tmp_path):
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=red:s=16x16:d=2", "-c:v", "mpeg4",
                    "-f", "mp4", str(tmp_path / "v.m4b")], check=True)
    with pytest.raises(BookError, match="no audio"):
        m4b.read(tmp_path / "v.m4b")


def test_protected(monkeypatch, tmp_path):
    monkeypatch.setattr(m4b, "_probe", lambda path: {"format": {"duration": "9"}, "streams": [
        {"codec_type": "audio", "codec_tag_string": "drms"}]})
    with pytest.raises(BookError, match="protected"):
        m4b.read(tmp_path / "x.m4b")

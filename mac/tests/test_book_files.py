import json
import struct
import subprocess
import threading
import time
from dataclasses import replace

import pytest

from podsync import audio, book_files, m4b
from podsync.audio import AudioError, Stopped
from podsync.converter import Converter

never = lambda: False


def make(book, cache, stopped=never, report=lambda percent: None):
    book_files.make(book, cache, stopped, report)
    return book_files.cached(cache, book.id)


def picture(path, color, size="60x60"):
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", f"color={color}:s={size}", "-frames:v", "1",
                    str(path)], check=True)


def pixel(data, x, y):
    value, = struct.unpack_from("<H", data, (y * 136 + x) * 2)
    return value >> 11, value >> 5 & 63, value & 31


def test_makes_all_three_files(make_book, tmp_path):
    book = m4b.read(make_book("a.m4b", seconds=4, title="Títle", artist="A", album="S, Book 1",
                              chapters=[("One “1”", 0), ("Two", 1500)]))
    files = make(book, tmp_path / "cache")
    info = json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-show_streams", "-show_format",
                                               "-show_chapters", "-of", "json", files["mp3"]]))
    stream, = info["streams"]
    assert (stream["codec_name"], stream["channels"], stream["sample_rate"], stream["bit_rate"]) \
        == ("mp3", 1, "44100", "64000")
    assert float(info["format"]["duration"]) == pytest.approx(4, abs=0.1) and info["chapters"] == []
    assert (info["format"]["tags"]["title"], info["format"]["tags"]["album"]) == ("Títle", "S")
    assert json.loads(files["json"].read_text()) == {"version": 1, "chapters": [
        {"title": "One “1”", "start_ms": 0}, {"title": "Two", "start_ms": 1500}]}
    assert files["cover"].read_bytes() == b"\x41\x00" * 136 * 136
    assert book_files.ready(tmp_path / "cache", book.id)
    assert len(list((tmp_path / "cache/books").iterdir())) == 3


def test_cover_inside_the_book(make_book, tmp_path):
    source = make_book("a.m4b")
    picture(tmp_path / "red.png", "red", "80x40")
    picture(tmp_path / "books/cover.jpg", "blue")
    whole = source.with_name("b.m4b")
    subprocess.run(["ffmpeg", "-v", "error", "-i", str(source), "-i", str(tmp_path / "red.png"), "-map", "0:a", "-map", "1:v",
                    "-c", "copy", "-disposition:v:0", "attached_pic", "-f", "mp4", str(whole)], check=True)
    data = book_files.cover(whole, tmp_path / "x", never)
    assert len(data) == 36992
    red, green, blue = pixel(data, 68, 68)
    assert red >= 30 and green <= 2 and blue <= 1
    red, green, blue = pixel(data, 68, 5)  # above a wide picture: nearly the background
    assert red <= 1 and green <= 4 and blue <= 2


@pytest.mark.parametrize("name", ["cover.jpg", "cover.png", "100% a.png"])
def test_cover_beside_the_book(name, make_book, tmp_path):
    source = make_book("100% a.m4b")
    picture(tmp_path / "books" / name, "blue")
    red, green, blue = pixel(book_files.cover(source, tmp_path / "x", never), 68, 68)
    assert blue >= 29 and red <= 1


def test_failures_leave_nothing(make_book, tmp_path):
    source = make_book("a.m4b")
    book = m4b.read(source)
    cache = tmp_path / "cache"
    for wrong, reason in ((replace(book, duration_s=60), "incomplete"), (replace(book, file="/nowhere"), "has moved"),
                          (replace(book, duration_s=600_000), "too long")):
        with pytest.raises(AudioError, match=reason):
            make(wrong, cache)
    with pytest.raises(Stopped):
        make(m4b.read(make_book("long.m4b", seconds=300)), cache, lambda: True)
    assert not any(cache.rglob("*.*"))


def test_pruning(tmp_path):
    folder = tmp_path / "books"
    folder.mkdir()
    for name in ("a.mp3", "a.json", "a.cover", "b.mp3", "b.cover", "c.mp3.converting"):
        (folder / name).touch()
    audio.prune_cache(tmp_path, set())  # podcasts leave books alone
    assert len(list(folder.iterdir())) == 6
    book_files.prune(tmp_path, {"a"})
    book_files.tidy(tmp_path)
    assert sorted(p.name for p in folder.iterdir()) == ["a.cover", "a.json", "a.mp3"]


# In the background


def wait_for(condition):
    end = time.monotonic() + 10
    while not condition():
        assert time.monotonic() < end, "timed out"
        time.sleep(0.01)


@pytest.fixture
def slow(monkeypatch):
    """Conversions that wait to be let go, and the IDs of those started."""
    class Slow:
        go, started, most = threading.Event(), [], 0
    running = []

    def make(book, cache, stopped, report):
        Slow.started.append(book.title)
        running.append(book)
        Slow.most = max(Slow.most, len(running))
        try:
            report(42)
            while not Slow.go.wait(0.01):
                if stopped():
                    raise Stopped
            if book.title == "Bad":
                raise AudioError("Broken")
            for path in book_files.cached(cache, book.id).values():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
        finally:
            running.remove(book)
    monkeypatch.setattr(book_files, "make", make)
    Slow.go.clear()
    Slow.started.clear()
    return Slow


def test_converter(library, book, slow, tmp_path, stop):
    converter = Converter(library, tmp_path, stop)
    shelf = [book(t) for t in ("A", "B", "Bad", "D", "Unwanted")]
    for item in shelf:
        library.add_book(item)
    library.want_books([b.id for b in shelf[:4]], True)
    converter.wake()
    converter.wake()
    wait_for(lambda: converter.progress() == {shelf[0].id: 42, shelf[1].id: 42})
    library.want_books([shelf[0].id], False)  # stops at once, and the next one starts
    wait_for(lambda: slow.started == ["A", "B", "Bad"])
    slow.go.set()
    wait_for(lambda: not converter.progress() and "D" in slow.started)
    converter.finish()
    assert slow.most == 2 and slow.started == ["A", "B", "Bad", "D"]
    assert [book_files.ready(tmp_path, b.id) for b in shelf] == [False, True, False, True, False]
    assert library.book(shelf[2].id).error == "Broken"
    assert converter.take_done() == {b.id for b in shelf[1:4]} and converter.take_done() == set()
    converter.wake()  # not tried again by itself
    converter.finish()
    assert slow.started.count("Bad") == 1
    library.want_books([shelf[2].id], True)  # but ticking it does
    converter.wake()
    converter.finish()
    assert slow.started.count("Bad") == 2


def test_converter_leaves_books_on_the_player(library, book, slow, tmp_path, stop):
    slow.go.set()
    item = book("A")
    library.add_book(item)
    library.want_books([item.id], True)
    for ending in ("mp3", "json", "cover"):
        library.record_copy("player", f"_books/{item.stem}.{ending}", 1)
    converter = Converter(library, tmp_path, stop)
    converter.wake()
    converter.finish()
    assert slow.started == []
    converter.missing_from_player({item.id})
    converter.finish()
    assert slow.started == ["A"]


def test_converter_stops_with_the_app(library, book, slow, tmp_path, stop):
    item = book("A")
    library.add_book(item)
    library.want_books([item.id], True)
    converter = Converter(library, tmp_path, stop)
    converter.wake()
    wait_for(lambda: slow.started)
    stop.set()
    converter.finish()
    assert converter.progress() == {} and library.book(item.id).error is None

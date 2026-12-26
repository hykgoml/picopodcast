"""Puts podcasts on a pretend card with the real Mac app code, then uses it with the player's code.

Run with the Mac app's environment: uv run --project ../mac python tests/test_card.py
"""

import json
import plistlib
import random
import re
import shutil
import subprocess
import sys
import tempfile
from contextlib import contextmanager
from pathlib import Path

ROOT = Path(__file__).parent.parent
from podsync.card import Card  # noqa: E402

work = Path(tempfile.mkdtemp())
IDS = [f"{n:016x}" for n in (0xfedcba9876543210, 0x11, 0x22, 0x33)]


def run(*command) -> str:
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True)
    assert done.returncode == 0, f"{command}\n{done.stdout}\n{done.stderr}"
    return done.stdout


def build(name: str, *sources: str) -> Path:
    tool = work / name
    fat = ROOT / "third_party/fatfs"
    run("cc", "-std=c11", "-g", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests'}", "-isystem", fat, "-isystem", ROOT / "third_party",
        *(ROOT / "src" / f for f in ("sd.c", "disk.c", "json.c", "card.c", "decoder.c")),
        *(ROOT / f for f in ("tests/fake_card.c", *sources)), fat / "ff.c", fat / "ffunicode.c", "-o", tool)
    return tool


@contextmanager
def mounted(image: Path):
    out = subprocess.run(["hdiutil", "attach", "-plist", "-nobrowse", "-imagekey", "diskimage-class=CRawDiskImage", image],
                         capture_output=True, check=True).stdout
    parts = plistlib.loads(out)["system-entities"]
    part = next(p for p in parts if p.get("mount-point"))
    try:
        yield Path(part["mount-point"])
    finally:
        run("hdiutil", "detach", part["dev-entry"])


def make_image(name: str, style: str = "MS-DOS FAT32", size: str = "64m") -> Path:
    run("hdiutil", "create", "-size", size, "-fs", style, "-volname", "POD", "-layout", "MBRSPUD",
        work / f"{name}.dmg")
    run("hdiutil", "convert", work / f"{name}.dmg", "-format", "UDTO", "-o", work / name)
    image = work / f"{name}.img"
    (work / f"{name}.cdr").rename(image)
    image.chmod(0o644)
    with image.open("ab") as f:  # real cards come in steps of 512 KB
        f.truncate(-(-image.stat().st_size // 524288) * 524288)
    return image


def episode(id: str, title: str, path: str, published="2026-12-11", duration=54) -> dict:
    return {"id": id, "title": title, "path": path, "published": published, "duration_s": duration,
            "size_bytes": 1, "pinned": False}


SHOWS = [
    {"id": "a" * 16, "title": "Café “Radio” \\ 日本 🎧", "episodes": [
        episode(IDS[0], "The \"Flight\" Before", "Cafe Radio/2026-12-11 The Flight Before [fedcba98].mp3"),
        episode(IDS[1], "Undated", "Cafe Radio/Undated [00000000].mp3", None, None)]},
    {"id": "b" * 16, "title": "Serial", "episodes": [
        episode(IDS[2], "x" * 400, "Serial/" + "y" * 80 + " [00000000].mp3")]},
    {"id": "c" * 16, "title": "Nothing", "episodes": []},
]


def fill(root: Path, clip: Path, shows=SHOWS) -> None:
    card = Card(root)
    card.set_up()
    card.write_library(shows)
    card.write_settings({"settings": {"skip_back_s": 30, "skip_forward_s": 45, "max_volume": 70, "brightness": 50,
                                      "screen_timeout_s": 0, "autoplay": False, "sleep_timer_min": 15,
                                      "status_light": 0, "sound_bars": 0, "screen_while_playing": 2},
                         "requests": {"pair_headphones": 1, "forget_headphones": 0, "clear_progress": 0}})
    for show in shows:
        for e in show["episodes"]:
            path = card.base / e["path"]
            path.parent.mkdir(exist_ok=True)
            shutil.copyfile(clip, path)


def copy(image: Path, name: str) -> Path:
    return Path(shutil.copyfile(image, work / name))


tool = build("tool", "tests/card_tool.c")
whole = build("whole", "tests/app_tool.c", "src/app.c", "src/ui.c", "src/gfx.c", "src/font_data.c", "src/logo.c", "src/logo_data.c",
              "src/spectrum.c", "src/usb_card.c")


def player(image: Path, *words) -> str:
    return run(tool, image, *words)


def check_disk(image: Path) -> None:
    """The filesystem is sound, apart from a little unused space after a power cut."""
    out = subprocess.run(["hdiutil", "attach", "-plist", "-nomount", "-imagekey", "diskimage-class=CRawDiskImage", image],
                         capture_output=True, check=True).stdout
    parts = plistlib.loads(out)["system-entities"]
    device = next(p["dev-entry"] for p in parts if "FAT" in p.get("content-hint", "").upper())
    try:
        text = subprocess.run(["fsck_msdos", "-n", device.replace("/dev/disk", "/dev/rdisk")],
                              capture_output=True, text=True)
        said = text.stdout + text.stderr
        bad = [line for line in said.splitlines() if re.search(
            r"cross-link|corrupt|invalid|bad|out of range|truncat|less than|larger", line, re.I)]
        assert not bad, said
    finally:
        run("hdiutil", "detach", device)


clip = work / "clip.mp3"
run(ROOT / "tools/make_clip.sh", clip)
base = make_image("base")
with mounted(base) as root:
    fill(root, clip)
    (root / "holiday.txt").write_text("mine")


def test_reads_what_the_mac_wrote() -> None:
    for kind in ((), ("old",)):
        out = player(base, *kind, "load", "show", "writes")
        assert "state ready\nshows 2\nepisodes 3\ncut 0" in out, out
        assert "show Café “Radio” \\ 日本 🎧\n" in out
        assert f"episode {IDS[0]} 2026-12-11 54 0 0 The \"Flight\" Before\n" in out
        assert f"episode {IDS[1]} 0-0-0 0 0 0 Undated\n" in out
        assert f" {'x' * 120}\n" in out
        assert "requests 1 0 0\nmac 30 45 70 50 0 0 15 0 0 2\nseen -1" in out
        assert "writes 0" in out  # only looking changes nothing


def test_episodes_are_read_exactly() -> None:
    for kind in ((), ("old",), ("mistakes", "40")):
        for i in range(3):
            player(base, *kind, "load", "copy", i, work / "out.mp3")
            assert (work / "out.mp3").read_bytes() == clip.read_bytes()
    length, half = map(int, re.findall(r"\d+", player(base, "load", "decode", 2)))
    assert abs(length - 2 * half) < 300, (length, half)


def test_mac_reads_what_the_player_wrote() -> None:
    image = copy(base, "saved.img")
    out = player(image, "load", "at", 0, 25, 0, "at", 2, 0, 1, "save", "player", "save", "insert", "load", "show")
    assert f"current {IDS[2]}" in out and f"{IDS[0]} 2026-12-11 54 25 0" in out and f"{IDS[2]} 2026-12-11 54 0 1" in out
    assert "seen 30 45 70 50 0 0 15 0 0 2\nown 10 45 60 50 0 0 15 2 1 1" in out and "volume 65" in out, out
    check_disk(image)
    with mounted(image) as root:
        card = Card(root)
        assert card.progress() == ([(IDS[0], 25, False), (IDS[2], 0, True)], None)
        status = card.status()
        assert [(h.name, h.working) for h in status.headphones] == [('Ear"Fun\\ é', True), ("Cut ?", False)]
        assert status.handled == {"pair_headphones": 1, "forget_headphones": 2, "clear_progress": 3}
        assert (root / "holiday.txt").read_text() == "mine"


def test_losing_power_at_any_moment_keeps_the_old_or_new_place() -> None:
    start = copy(base, "before.img")
    player(start, "load", "at", 0, 20, 0, "save", "player")
    total = int(re.search(r"writes (\d+)", player(copy(start, "cut.img"), "load", "at", 0, 40, 0, "save", "writes"))[1])
    places = []
    for cut in range(total + 1):
        image = copy(start, "cut.img")
        player(image, "load", "at", 0, 40, 0, "cut", cut, "save")
        out = player(image, "load", "show")
        assert "state ready" in out, (cut, out)
        places.append(int(re.search(rf"{IDS[0]} 2026-12-11 54 (\d+) 0", out)[1]))
        check_disk(image)
        with mounted(image) as root:  # the Mac sees the same place
            assert Card(root).progress()[0] == [(IDS[0], places[-1], False)], cut
        assert "saved 1" in player(image, "load", "at", 0, 50, 0, "save")  # and it carries on working
    assert set(places) == {20, 40} and places == sorted(places), places
    print(f"   power cut at each of {total + 1} moments")

    total = int(re.search(r"writes (\d+)", player(copy(start, "cut.img"), "load", "player", "writes"))[1])
    for cut in range(total + 1):
        image = copy(start, "cut.img")
        player(image, "load", "cut", cut, "player")
        assert "volume 65" in player(image, "load", "show"), cut


def test_clear_request() -> None:
    image = copy(base, "clear.img")
    player(image, "load", "at", 0, 20, 0, "save")
    with mounted(image) as root:
        card = Card(root)
        settings = card.settings()
        settings["requests"]["clear_progress"] = 1
        card.write_settings({k: settings[k] for k in ("settings", "requests")})
        assert card.progress(1) == ([], None)  # still the old places, so the Mac ignores them
    assert "cleared 1" in (out := player(image, "load", "show")) and f"{IDS[0]} 2026-12-11 54 0 0" in out
    player(image, "load", "at", 0, 7, 0, "save")
    with mounted(image) as root:
        assert Card(root).progress(1) == ([(IDS[0], 7, False)], None)


def test_card_pulled_out_or_swapped() -> None:
    out = player(copy(base, "pull.img"), "load", "here", "pull", "here", "at", 0, 5, 0, "save", "load", "show",
                 "insert", "here", "load", "show")
    assert re.findall(r"here \d|saved \d|state \w+", out) == \
        ["here 1", "here 0", "saved 0", "state none", "here 0", "state ready"], out
    other = copy(base, "other.img")
    before = other.read_bytes()
    out = player(copy(base, "first.img"), "load", "at", 0, 5, 0, "swap", other, "save", "save")
    assert out.count("saved 0") == 2 and other.read_bytes() == before  # the new card was not written to


def test_mistakes_on_the_wires_are_corrected() -> None:
    image = copy(base, "noisy.img")
    out = player(image, "mistakes", 15, "load", "at", 0, 33, 0, "save", "insert", "load", "show")
    assert "saved 1" in out and f"{IDS[0]} 2026-12-11 54 33 0" in out


def test_odd_cards() -> None:
    def state(change) -> str:
        image = copy(base, "odd.img")
        with mounted(image) as root:
            change(root / "podcasts")
        return re.search(r"state (\w+)", player(image, "load", "show"))[1]

    library = json.dumps({"version": 1, "shows": SHOWS})
    assert state(lambda p: None) == "ready"
    assert state(lambda p: shutil.rmtree(p)) == "empty"
    assert state(lambda p: (p / "library.json").unlink()) == "empty"
    assert state(lambda p: (p / "library.json").write_text('{"version": 2, "shows": []}')) == "version"
    assert state(lambda p: (p / "library.json").write_text('{"shows": [], "later": {}, "version": 2}')) == "version"
    assert state(lambda p: (p / "library.json").write_text(library)) == "ready"  # with escapes
    assert state(lambda p: (p / "progress.json").write_text("rubbish")) == "ready"
    assert state(lambda p: (p / "settings.json").write_text("{")) == "ready"
    random.seed(1)
    for _ in range(12):
        cut = random.randrange(len(library))
        assert state(lambda p: (p / "library.json").write_text(library[:cut])) == "damaged", cut
    assert "state unreadable" in player(make_image("exfat", "ExFAT"), "load", "show")

    image = copy(base, "newer.img")  # positions from a newer version are left alone
    with mounted(image) as root:
        (root / "podcasts/progress.json").write_text('{"version": 2, "new": [1]}')
    player(image, "load", "at", 0, 5, 0, "save")
    with mounted(image) as root:
        assert (root / "podcasts/progress.json").read_text() == '{"version": 2, "new": [1]}'

    for path in ("../holiday.txt", "a/../../holiday.txt", "/holiday.txt", "missing.mp3"):
        image = copy(base, "path.img")
        with mounted(image) as root:
            Card(root).write_library([{"id": "a", "title": "t", "episodes": [episode(IDS[0], "t", path)]}])
        assert "size 0" in player(image, "load", "copy", 0, work / "x"), path


def test_many_episodes() -> None:
    image = copy(base, "many.img")
    with mounted(image) as root:
        Card(root).write_library([{"id": "a", "title": f"Show {s}", "episodes": [
            episode(f"{s * 100 + e + 1:016x}", f"Episode {e} with a title of a fairly usual length", "p/q.mp3")
            for e in range(10)]} for s in range(150)])
    out = player(image, "load", "show")
    assert "state ready\nshows 100\nepisodes 1000\ncut 1" in out, out[:200]


# Books

BOOK_IDS = [f"{n:016x}" for n in (0xb1, 0xb2, 0xb3, 0xb4)]


def book(n: int, title: str, number=None, series=None, mark=0, position=0, finished=False, duration=54) -> dict:
    return {"id": BOOK_IDS[n], "title": title, "author": f"Author {n}", "series": series, "number": number,
            "path": f"{title} [{n:08x}]", "duration_s": duration, "size_bytes": 1, "mark": mark,
            "position_s": position, "finished": finished}


SHELF = [book(0, "Alone"), book(1, "Début", "1", "The Series"), book(2, "Second", "2.5", "The Series"),
         book(3, "Third", "3", "The Series")]
CHAPTERS = [{"title": "Prologue", "start_ms": 0}, {"title": "Chapter 1: " + "é" * 40, "start_ms": 15000},
            {"title": "Chapter 2", "start_ms": 30000}]
COVER = b"\x34\x12" * 18495 + b"\xcd\xab"


def shelve(root: Path, shelf=SHELF, cleared=0, sound=None) -> None:
    card = Card(root)
    card.write_books(shelf, cleared)
    for b in shelf:
        (card.books / f"{b['path']}.json").write_text(json.dumps({"version": 1, "chapters": CHAPTERS}, ensure_ascii=False))
        (card.books / f"{b['path']}.cover").write_bytes(COVER)
        shutil.copyfile(sound or clip, card.books / f"{b['path']}.mp3")


def with_books(name: str, *args, **options) -> Path:
    image = copy(base, name)
    with mounted(image) as root:
        shelve(root, *args, **options)
    return image


def places(image: Path) -> dict:
    with mounted(image) as root:
        return {id: rest for id, *rest in Card(root).book_places()}


def test_books_are_read() -> None:
    image = with_books("books.img")
    out = player(image, "load", "show", "books", "chapters", 1, "cover", 2, "writes")
    assert "state ready" in out and "lists 3 3 books 4 kept 0 0" in out and "episodes 3" in out, out
    assert f"book {BOOK_IDS[0]} [Alone] [Author 0] [] [] 54 mark 0 at 0 0" in out, out
    assert f"book {BOOK_IDS[2]} [Second] [Author 2] [The Series] [2.5] 54" in out
    assert "chapters 1 3\n0 Prologue\n15000 Chapter 1: " + "é" * 14 + "\n30000 Chapter 2" in out, out
    assert "cover 1 1234 abcd" in out and "writes 0" in out
    with mounted(image) as root:
        books = Card(root).books
        (books / "Alone [00000000].json").write_text("{")
        (books / "Début [00000001].json").unlink()
        (books / "Second [00000002].json").write_text(json.dumps({"version": 1, "chapters": [
            {"title": f"{n}", "start_ms": n * 1000} for n in range(400)]}))
        (books / "Alone [00000000].cover").write_bytes(b"short")
        (books / "Début [00000001].cover").unlink()
    out = player(image, "load", "chapters", 0, "chapters", 1, "chapters", 2, "cover", 0, "cover", 1)
    assert out.count("chapters 0 1\n0 Whole book") == 2 and "chapters 1 300\n" in out and out.count("cover 0") == 2


def test_books_in_their_first_folder() -> None:
    image = with_books("first_layout.img")
    with mounted(image) as root:
        new, old = Card(root).books, Card(root).base
        listed = json.loads((new / "books.json").read_text())
        for b in listed["books"]:
            b["path"] = "_books/" + b["path"]
        shutil.move(new, old / "_books")
        (old / "_books/books.json").unlink()
        (old / "books.json").write_text(json.dumps(listed))
    out = player(image, "load", "books", "chapters", 1, "cover", 2)
    assert "books 4" in out and "chapters 1 3" in out and "cover 1 1234 abcd" in out, out


def test_book_places_go_both_ways() -> None:
    shelf = [book(0, "Alone", position=20), book(1, "B", mark=3, finished=True), book(2, "C")]
    image = with_books("places.img", shelf)
    out = player(image, "load", "books")
    assert "mark 0 at 20 0" in out and "mark 3 at 0 1" in out  # what the Mac says, until the player knows better
    player(image, "load", "bookat", 0, 33, 0, "bookat", 1, 5, 0, "at", 0, 7, 0, "save")
    check_disk(image)
    assert places(image) == {BOOK_IDS[0]: [0, 33, False], BOOK_IDS[1]: [3, 5, False], BOOK_IDS[2]: [0, 0, False]}
    with mounted(image) as root:
        shelve(root, [book(0, "Alone", position=1), book(1, "B", mark=4, position=50), book(2, "C")])
    out = player(image, "load", "books", "show")
    assert "mark 0 at 33 0" in out and "mark 4 at 50 0" in out and f"{IDS[0]} 2026-12-11 54 7 0" in out, out


def test_clearing_book_places() -> None:
    for cleared, expected in ((0, "at 0 0"), (1, "at 20 0")):  # the Mac's list from before the request, and after
        image = with_books("cleared.img", [book(0, "Alone", position=20)], cleared=0)
        player(image, "load", "bookat", 0, 40, 0, "save")
        with mounted(image) as root:
            shelve(root, [book(0, "Alone", position=20)], cleared=cleared)
            send(root, (0, 0, 1))
        out = player(image, "load", "books", "show")
        assert f"mark 0 {expected}" in out and "cleared 1" in out, out


def test_unreadable_lists_keep_places() -> None:
    whole_list = with_books("lists.img", [book(0, "Alone", mark=2), book(1, "B")])
    player(whole_list, "load", "bookat", 0, 40, 0, "at", 0, 9, 0, "save")
    for text in (None, "{", '{"version": 2, "books": []}'):
        image = copy(whole_list, "bad.img")
        with mounted(image) as root:
            file = Card(root).books / "books.json"
            file.write_text(text) if text else file.unlink()
        out = player(image, "load", "books", "at", 0, 12, 0, "save")
        assert "books 0 kept 0 2" in out, out
        assert places(image)[BOOK_IDS[0]] == [2, 40, False]
    image = copy(whole_list, "bad.img")
    with mounted(image) as root:
        (Card(root).base / "library.json").write_text("{")
    out = player(image, "load", "show", "books", "bookat", 0, 41, 0, "save")
    assert "state ready" in out and "lists 1 3 books 2 kept 1 0" in out, out
    with mounted(image) as root:
        assert Card(root).progress()[0] == [(IDS[0], 9, False)]
    with mounted(image) as root:  # only books, no podcasts at all
        (Card(root).base / "library.json").unlink()
    assert "state ready" in player(image, "load", "show")


def test_books_survive_losing_power() -> None:
    start = with_books("before.img", [book(0, "Alone")])
    player(start, "load", "bookat", 0, 20, 0, "save", "player")
    total = int(re.search(r"writes (\d+)", player(copy(start, "cut.img"), "load", "bookat", 0, 40, 0, "save", "writes"))[1])
    seen = []
    for cut in range(total + 1):
        image = copy(start, "cut.img")
        player(image, "load", "bookat", 0, 40, 0, "cut", cut, "save")
        seen.append(int(re.search(r"mark 0 at (\d+)", player(image, "load", "books"))[1]))
    assert set(seen) == {20, 40} and seen == sorted(seen), seen


def test_jumping_in_a_large_book() -> None:
    sound = work / "large.bin"
    sound.write_bytes(random.Random(1).randbytes(40_000_000))
    image = with_books("large.img", [book(0, "Alone")], sound=sound)
    out = player(image, "load", "hop", 0, sound)
    size, reads = map(int, re.search(r"hopped (\d+) reads (\d+)", out).groups())
    assert size == 40_000_000 and reads < 200 * 4, out  # without walking through the file table


def test_free_space() -> None:
    image = with_books("space.img")
    free, total, cluster, _ = map(int, re.search(r"space (\d+) (\d+) (\d+) calls (\d+)", player(image, "load", "space")).groups())
    with mounted(image) as root:
        disk = shutil.disk_usage(root)
        # macOS leaves a cluster or so out of the total
        assert free * cluster == disk.free and abs(total * cluster - disk.total) <= 2 * cluster, (free, total, cluster, disk)
        (root / "more").write_bytes(b"x" * 3_000_000)
        disk = shutil.disk_usage(root)
    assert f"space {disk.free // cluster} " in player(image, "load", "space")


# The whole player. Clips last 54 s; the first show has two episodes.

LIST = [{"id": "a" * 16, "title": "One", "episodes": [episode(IDS[0], "First", "One/a.mp3"),
                                                      episode(IDS[1], "Second", "One/b.mp3"),
                                                      episode(IDS[2], "Third", "One/c.mp3")]},
        {"id": "b" * 16, "title": "Two", "episodes": [episode(IDS[3], "Other", "Two/d.mp3")]}]
EASY = {"skip_back_s": 15, "skip_forward_s": 30, "max_volume": 80, "brightness": 75, "screen_timeout_s": 120,
        "autoplay": True, "sleep_timer_min": 0, "status_light": 1, "sound_bars": 1, "screen_while_playing": 0}


def easy(name: str, requests=(0, 0, 0), **settings) -> Path:
    image = copy(base, name)
    with mounted(image) as root:
        fill(root, clip, LIST)
        send(root, requests, **settings)
    return image


def send(root: Path, requests=(0, 0, 0), **settings) -> None:
    Card(root).write_settings({"settings": EASY | settings, "requests": dict(
        zip(("pair_headphones", "forget_headphones", "clear_progress"), requests, strict=True))})


def use(image: Path, *words) -> list[str]:
    out = run(whole, image, *words)
    return [line.split(" ", 1)[1] for line in out.splitlines() if line.startswith(("now ", "extra ", "sent "))]


def test_play_and_carry_on_after_losing_power() -> None:
    image = easy("play.img")
    said = use(image, "wait", 2000, "now", "press", "YAAA", "wait", 10000, "now", "press", "A", "wait", 500, "now")
    assert said[0] == "-|-|paused|0 of 0|vol 70|ready"
    assert re.match(r"One\|First\|playing\|(9|10) of 54\|", said[1]), said
    paused = said[2].split("|")[3]
    said = use(image, "wait", 2000, "now", "press", "A", "press", "A", "wait", 5000, "now")
    assert said[0] == f"One|First|paused|{paused}|vol 70|ready", said  # exactly where it was paused
    assert "playing" in said[1]
    # Power lost while playing costs at most half a minute
    said = use(image, "wait", 2000, "now", "press", "AA", "wait", 34000, "now")
    playing_at = int(said[1].split("|")[3].split()[0])
    again = int(use(image, "wait", 2000, "now")[0].split("|")[3].split()[0])
    assert 0 <= playing_at - again <= 30 and again > int(paused.split()[0]), (playing_at, again)


def test_finishing_and_autoplay() -> None:
    image = easy("auto.img")
    said = use(image, "wait", 2000, "press", "YAAA", "press", "X", "wait", 30000, "now", "wait", 1000)
    assert said[0].startswith("One|Second|playing|"), said
    with mounted(image) as root:
        assert (IDS[0], 0, True) in Card(root).progress()[0]
        send(root, autoplay=False)
    said = use(image, "wait", 2000, "now", "press", "AA", "press", "XX", "wait", 5000, "now", "wait", 500)
    assert said[0].startswith("One|Second|paused|") and said[1].startswith("One|Second|paused|0 of 54"), said
    with mounted(image) as root:
        assert [e[2] for e in sorted(Card(root).progress()[0]) if e[0] in IDS[:2]] == [True, True]
        send(root, autoplay=True)
    # The last one in a show stops there
    said = use(image, "wait", 2000, "press", "YA", "press", "A", "press", "YY", "press", "A", "press", "XX",
               "wait", 5000, "now")
    assert said[0].startswith("One|Third|paused|0 of 54"), said


def test_switching_keeps_both_places() -> None:
    image = easy("switch.img")
    use(image, "wait", 2000, "press", "YAAA", "wait", 8000, "press", "BBY", "press", "AA", "wait", 6000, "now",
        "press", "A", "wait", 500)
    with mounted(image) as root:
        places = {id: position for id, position, _ in Card(root).progress()[0]}
        assert 7 <= places[IDS[0]] <= 9 and 5 <= places[IDS[3]] <= 7, places


def whole_books(name: str, shelf=SHELF, **settings) -> Path:
    image = easy(name, **settings)
    with mounted(image) as root:
        shelve(root, shelf)
    return image


def at(line: str) -> int:
    return int(line.split("|")[4].split()[0])


def test_book_plays_and_steps_back_on_return() -> None:
    image = whole_books("book.img", [book(0, "Alone", position=28), book(1, "B")])
    said = use(image, "wait", 2000, "press", "YYA", "press", "AA", "wait", 4000, "now", "press", "A", "wait", 1000,
               "now", "press", "A", "wait", 1000, "now", "press", "A", "wait", 301000, "now", "press", "AA", "wait", 500, "now")
    assert said[0].startswith("book|Alone|Chapter 1") and "playing|2" in said[0] and 20 <= at(said[0]) <= 23, said
    assert 0 <= at(said[2]) - at(said[1]) <= 2, said  # a short pause changes nothing
    assert 8 <= at(said[3]) - at(said[4]) <= 10 or at(said[4]) == 15, said  # a long one does
    place = places(image)[BOOK_IDS[0]][1]
    said = use(image, "wait", 2000, "now", "press", "AA", "wait", 1500, "now")
    assert "|paused|" in said[0] and at(said[0]) == place, said
    assert at(said[1]) <= max(15, place - 10) + 3, said  # not before the start of the chapter
    # Going to a podcast and back keeps both
    said = use(image, "wait", 2000, "press", "YAAA", "wait", 3000, "now", "press", "BBBYA", "wait", 500, "press", "AA",
               "wait", 1000, "now")
    assert said[0].startswith("One|First|playing") and said[1].startswith("book|Alone"), said


def test_counting_free_space_while_playing() -> None:
    image = whole_books("count.img")
    with mounted(image) as root:
        disk = shutil.disk_usage(root)
    said = use(image, "wait", 2000, "press", "YYA", "press", "AA", "wait", 1000, "info", "wait", 20000, "info", "now", "pull",
               "wait", 8000, "info")
    assert "info - " in said[0] and ", 0%, " in said[0], said
    got = re.search(r"info - (\d+) of (\d+) MB, 100%, 4 and 4", said[1])
    assert abs(int(got[1]) - disk.free / 1e6) < 2 and abs(int(got[2]) - disk.total / 1e6) < 2, (said, disk)
    assert "Alone" in said[2] and "|playing|2" in said[2] and "No card" in said[3], said


def test_book_chapters_and_end() -> None:
    image = whole_books("end.img", [book(1, "B", "1", "S"), book(2, "C", "2", "S")])
    said = use(image, "wait", 2000, "press", "YYA", "press", "AA", "press", "A", "wait", 1000, "chapter", 1, "wait", 1000, "now",
               "chapter", 1, "wait", 7000, "now", "chapter", -1, "wait", 1000, "now", "chapter", -1, "wait", 1000, "now",
               "chapter", 1, "chapter", 1, "wait", 26000, "now", "wait", 1000)
    assert [at(line) // 2 * 2 for line in said[:4]] in ([16, 36, 30, 16], [14, 36, 30, 14], [16, 36, 30, 14]), said
    assert said[4] == "book|B|Prologue|paused|0 of 54|over", said  # autoplay does not apply
    assert places(image)[BOOK_IDS[1]] == [0, 0, True]
    said = use(image, "wait", 2000, "press", "AA", "wait", 2000, "now", "wait", 1000)  # again from the start
    assert said[0].startswith("book|B|Prologue|playing|") and at(said[0]) <= 2, said
    assert places(image)[BOOK_IDS[1]][2] is False


def test_sleep_at_the_end_of_a_chapter() -> None:
    image = whole_books("sleep.img", [book(0, "Alone")], sleep_timer_min=1)
    said = use(image, "wait", 2000, "press", "YYA", "press", "AA", "wait", 18000, "now", "press", "A", "wait", 5000, "now")
    assert "|paused|15 of" in said[0] and "|playing|" in said[1], said
    said = use(easy("sleep2.img", sleep_timer_min=1), "wait", 2000, "press", "YAAA", "wait", 56000, "now")
    assert "|paused|" in said[0], said  # a podcast stops after the episode


def test_settings_from_both_sides() -> None:
    image = easy("settings.img", skip_back_s=30)
    assert "back 30 max 80" in use(image, "wait", 2000, "extra")[0]
    said = use(image, "wait", 2000, "setting", 0, 60, "press", "--", "wait", 3000, "now")
    assert "vol 60" in said[0]
    said = use(image, "wait", 2000, "now", "extra")
    assert "vol 60" in said[0] and "back 60 max 80" in said[1], said  # the player's own choice is kept
    with mounted(image) as root:
        assert [h.name for h in Card(root).status().headphones] == ["EarFun Free 2S"]
        send(root, skip_back_s=10, max_volume=50)
    said = use(image, "wait", 4000, "now", "extra")
    assert "vol 50" in said[0] and "back 10 max 50" in said[1], said  # a newer choice on the Mac wins


def test_requests_are_done_once() -> None:
    image = easy("requests.img", (1, 0, 0))
    assert "forgotten 0 searches 1 flash 1 0 0 written 1" in use(image, "wait", 5000, "extra")[0]
    with mounted(image) as root:
        assert Card(root).status().handled["pair_headphones"] == 1
    assert "searches 0 flash 1 0 0 written 0" in use(image, "flash", 1, 0, 0, "wait", 5000, "extra")[0]
    with mounted(image) as root:
        send(root, (1, 1, 1))
    assert "forgotten 1 searches 1 flash 1 1 1" in use(image, "flash", 1, 0, 0, "wait", 5000, "extra")[0]
    assert "forgotten 0 searches 0" in use(image, "flash", 1, 1, 1, "wait", 5000, "extra")[0]
    assert "searches 1" in use(image, "flash", 1, 1, 1, "unpaired", "wait", 5000, "extra")[0]  # nothing paired


def test_card_out_and_back_while_playing() -> None:
    image = easy("out.img")
    said = use(image, "wait", 2000, "press", "YAAA", "wait", 8000, "pull", "wait", 4000, "now", "insert", "wait", 4000,
               "now", "press", "AA", "wait", 1000, "now")
    assert said[0] == "-|-|paused|0 of 0|vol 70|No card", said
    assert re.match(r"One\|First\|paused\|(8|9) of 54", said[1]) and "playing" in said[2], said
    assert use(image, "pull", "wait", 4000, "now", "insert", "wait", 4000, "now")[1].endswith("ready")


def test_missing_episode_does_not_stop_the_rest() -> None:
    image = easy("missing.img")
    with mounted(image) as root:
        (root / "podcasts/One/a.mp3").unlink()
        (root / "podcasts/One/b.mp3").write_bytes(b"not sound" * 5000)
    said = use(image, "wait", 2000, "press", "YAAA", "wait", 2000, "now", "press", "YAAYA", "wait", 2000,
               "now", "press", "YAAYYA", "wait", 2000, "now")
    assert said[0].startswith("-|") and said[1].startswith("-|") and said[2].startswith("One|Third|playing"), said


def test_earbuds_lost_and_back() -> None:
    said = use(easy("buds.img"), "wait", 2000, "press", "YAAA", "wait", 4000, "off", "wait", 5000, "now", "on", "wait", 1000,
               "now")
    assert "paused|4 of" in said[0] and "playing|5 of" in said[1], said


def test_volume_is_shared_with_the_earbuds() -> None:
    def heard(line: str) -> tuple[int, int]:
        sent, loudest = re.fullmatch(r"(-?\d+) loudest (\d+)", line).groups()
        return int(sent), int(loudest)

    start = ("wait", 2000, "press", "YAAA", "wait", 1000)
    # Earbuds that do not take a volume: the sound itself gets quieter
    alone = [heard(line) for line in use(easy("alone.img"), *start, "sent", "press", "----", "sent")]
    assert alone[0][0] == 70 and alone[1][0] == 50 and 0 < alone[1][1] < alone[0][1], alone
    # Earbuds that do: they get the number and the sound stays whole
    image = easy("linked.img")
    said = use(image, "linked", *start, "sent", "press", "----", "sent", "touch", 35, "now", "sent",
               "touch", 100, "now", "sent", "wait", 3000)
    first, second, turned_down, third, turned_up, fourth = said
    assert heard(first)[0] == 70 and heard(second)[0] == 50 and heard(first)[1] > alone[0][1], said
    assert "vol 35" in turned_down and heard(third)[0] == 50, said  # not sent back to them
    assert "vol 80" in turned_up and heard(fourth)[0] == 80, said  # held at the maximum
    assert "vol 80" in use(image, "wait", 2000, "now")[0]


def test_idle_player_leaves_the_card_alone() -> None:
    image = easy("idle.img")
    use(image, "wait", 5000)
    assert "cardwrites 0" not in (first := use(image, "wait", 5000, "extra")[0])
    assert re.search(r"cardwrites (\d+)", use(image, "wait", 60000, "extra")[0])[1] == \
        re.search(r"cardwrites (\d+)", first)[1]


def synced(base: Path) -> Path:
    """The same card after the Mac has added a show and taken one away."""
    after = copy(base, "after.img")
    extra = {"id": "d" * 16, "title": "Over the cable", "episodes": [
        episode("44" * 8, "Fresh", "Over the cable/Fresh [44444444].mp3")]}
    with mounted(after) as root:
        shutil.rmtree(Card(root).base / "Serial")
        fill(root, clip, [SHOWS[0], extra])
    return after


PAIRED = ("flash", 1, 0, 0)  # the request on the card was dealt with before
TO_MAC = ("wait", 6000, "press", "YYYYYA", "wait", 200)


def usb_sync(*ways) -> None:
    after = synced(base)
    for end, *kind in ways:
        image = copy(base, "usb.img")
        out = run(whole, image, *PAIRED, *kind, "mac", after, end, *TO_MAC, "wait", 5000, "now", "macdid", "mistakes", 0,
                  "press", "YAA", "wait", 1000, "now")
        assert re.search(r"macdid read \d{6} wrote \d{3,}", out), out
        assert "ready" in out and "Card: 2 shows, 3 episodes" in out, out
        assert image.read_bytes()[:512] == after.read_bytes()[:512]
        check_disk(image)
        with mounted(image) as root:
            assert (Card(root).base / "Over the cable/Fresh [44444444].mp3").read_bytes() == clip.read_bytes()
            assert not (Card(root).base / "Serial").exists()
            assert (root / "holiday.txt").read_text() == "mine"


def test_usb_sync_ejected() -> None:
    usb_sync(("eject",), ("eject", "mistakes", 300))


def test_usb_sync_cut_off() -> None:
    usb_sync(("stop",), ("unplug",))


def test_usb_keeps_places_and_stops_playing() -> None:
    # The place is on the card before the Mac sees it, and playing carries on from there after
    image = copy(base, "usb.img")
    out = run(whole, image, *PAIRED, "wait", 3000, "press", "YAAA", "wait", 20000, "now", "press", "BBBYYYYA", "wait", 4000,
              "press", "BB", "wait", 3000, "now")
    before, after = [line for line in out.splitlines() if line.startswith("now")]
    assert "playing" in before and "paused" in after and before.split("|")[1] == after.split("|")[1], out
    with mounted(image) as root:
        places = Card(root).progress()[0]
    assert places and places[0][0] == IDS[0] and 18 <= places[0][1] <= 24, (places, out)


def test_usb_refusals() -> None:
    after = synced(base)
    image = copy(base, "usb.img")
    out = run(whole, image, *PAIRED, "alone", *TO_MAC, "now")
    assert out.splitlines()[-1].endswith("ready") and "The Mac can" not in out, out
    out = run(whole, image, *PAIRED, "pull", *TO_MAC, "now")
    assert "No card" in out.splitlines()[-1] and "The Mac can" not in out, out
    out = run(whole, image, *PAIRED, "mac", after, "eject", "wait", 6000, "look", "wait", 6000, "now")  # looking only
    assert "mac write failed" in out and "0 KB written" in out, out


def test_usb_losing_power() -> None:
    # What was being copied may be lost, but nothing is written in the wrong place
    after = synced(base)
    new = after.read_bytes()
    for cut in (0, 1, 7, 40, 150):
        image = copy(base, "usb.img")
        out = run(whole, image, *PAIRED, "wait", 6000, "cut", cut, "mac", after, "eject", "press", "YYYYYA", "wait", 200, "now")
        assert out.splitlines()[-1].endswith("No card"), out
        now, changed = image.read_bytes(), 0
        old = image.with_name("usb.img.lent").read_bytes()
        for at in range(0, len(now), 512):
            sector = now[at:at + 512]
            if sector != old[at:at + 512]:
                assert sector == new[at:at + 512], (cut, at)
                changed += 1
        assert changed <= cut


for name, test in list(globals().items()):
    if name.startswith("test_") and (len(sys.argv) < 2 or sys.argv[1] in name):
        test()
        print("ok", name)
shutil.rmtree(work)

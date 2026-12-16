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


def build() -> Path:
    tool = work / "tool"
    fat = ROOT / "third_party/fatfs"
    run("cc", "-std=c11", "-g", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
        f"-I{ROOT / 'src'}", "-isystem", fat, "-isystem", ROOT / "third_party",
        *(ROOT / "src" / f for f in ("sd.c", "disk.c", "json.c", "card.c", "decoder.c")),
        *(ROOT / "tests" / f for f in ("fake_card.c", "card_tool.c")), fat / "ff.c", fat / "ffunicode.c", "-o", tool)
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
                                      "screen_timeout_s": 0, "autoplay": False, "sleep_timer_min": 15},
                         "requests": {"pair_headphones": 1, "forget_headphones": 0, "clear_progress": 0}})
    for show in shows:
        for e in show["episodes"]:
            path = card.base / e["path"]
            path.parent.mkdir(exist_ok=True)
            shutil.copyfile(clip, path)


def copy(image: Path, name: str) -> Path:
    return Path(shutil.copyfile(image, work / name))


tool = build()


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
        assert "requests 1 0 0\nmac 30 45 70 50 0 0 15\nseen -1" in out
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
    assert "seen 30 45 70 50 0 0 15\nown 10 45 60 50 0 0 15" in out and "volume 65" in out, out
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


for name, test in list(globals().items()):
    if name.startswith("test_") and (len(sys.argv) < 2 or sys.argv[1] in name):
        test()
        print("ok", name)
shutil.rmtree(work)

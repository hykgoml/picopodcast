# /// script
# dependencies = ["pillow"]
# ///
"""Presses buttons and compares the screens with the approved designs in tests/screens."""

import sys
from pathlib import Path

from PIL import Image, ImageChops

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE.parent / "simulator"))
from screens import H, Player, W  # noqa: E402

OUT = Path(sys.argv[1]) if len(sys.argv) > 1 else None
worst = 0.0


def check(player: Player, name: str) -> None:
    """Allow small differences: curved edges and the screen's 65,536 colors."""
    global worst
    image, design = player.image(), Image.open(HERE / "screens" / f"{name}.png").convert("RGB")
    difference = ImageChops.difference(image, design).convert("L").point(lambda v: 255 if v > 40 else 0)
    wrong = difference.histogram()[255] / (W * H)
    worst = max(worst, wrong)
    if OUT:
        image.save(OUT / f"{name}.png")
        difference.save(OUT / f"{name}-diff.png")
    print(f"{name}: {wrong:.2%} of pixels differ")
    assert wrong < 0.01, name


def same(a: Image.Image, b: Image.Image) -> bool:
    return ImageChops.difference(a, b).getbbox() is None


def test_designs() -> None:
    p = Player()
    check(p, "home")
    p.press("YAYYYY")
    check(p, "podcasts")
    p.press("A")
    check(p, "episodes")
    p.press("A")
    p.lib.fake_position(1052000, 2500000)
    p.wait(20)
    check(p, "playing")
    p.key("X", True)
    p.wait(520)  # one step up
    p.key("X", False)
    p.lib.fake_position(1052000, 2500000)
    p.press("Y", 520)
    check(p, "volume")
    assert p.number("fake_skips") == 0  # holding is not skipping
    p.wait(1600)
    p.press("A")
    p.lib.fake_position(1052000, 2500000)
    p.wait(20)
    check(p, "paused")
    p.press("A")
    p.lib.fake_position(4652000, 6100000)
    p.wait(20)
    check(p, "over_an_hour")
    p.press("BBBBYA")  # back home, then Earbuds (Podcasts is selected on return)
    check(p, "earbuds")
    p.press("BYAYY")
    check(p, "settings")


def test_skip_and_volume_limits() -> None:
    p = Player()
    p.press("YAAA")
    p.press("XYX")
    assert p.number("fake_skips") == 3
    p.press("X", 4000)  # stops at the maximum, which is 80
    top = p.image()
    p.press("X", 1000)
    assert same(top.crop((0, 90, W, 205)), p.image().crop((0, 90, W, 205)))


def test_volume_buttons() -> None:
    p = Player()
    p.press("YA")
    before = p.image()
    p.press("+")  # 75
    if OUT:
        p.image().save(OUT / "volume-in-list.png")
    assert p.volume == 75
    assert same(before.crop((0, 0, W, 205)), p.image().crop((0, 0, W, 205)))  # stays on the list
    p.wait(2600)
    assert same(before, p.image())
    p.press("+", 3000)
    assert p.volume == 80  # the maximum
    p.press("-", 1000)
    assert 40 <= p.volume <= 60
    p.press("-", 5000)
    assert p.volume == 0
    p.wait(121000)
    assert not p.awake
    p.press("++")
    assert p.volume == 10 and not p.awake  # works in a pocket
    p.press("B")
    assert p.awake
    p.press("AAA")  # playing
    p.press("+")
    assert p.volume == 15 and p.number("fake_skips") == 0


def test_screen_sleeps_and_first_press_only_wakes() -> None:
    p = Player()
    before = p.image()
    p.wait(119000)
    assert p.awake
    p.wait(1100)
    assert not p.awake
    p.press("A")
    assert p.awake and same(before, p.image())


def test_playing_press_that_wakes_does_not_skip() -> None:
    p = Player()
    p.press("YAAA")
    p.wait(121000)
    assert not p.awake
    p.press("X")
    assert p.awake and p.number("fake_skips") == 0
    p.press("X")
    assert p.number("fake_skips") == 1


def test_lists_wrap_and_repeat() -> None:
    p = Player()
    top = p.image()
    p.press("YYYY")
    assert same(top, p.image())
    p.press("YA")
    start = p.image()
    p.press("X")  # wraps to the last show
    assert not same(start, p.image())
    p.press("A")  # which is empty
    p.press("AB")
    p.press("Y", 1500)  # holding keeps moving
    p.press("B")


def test_long_titles_move() -> None:
    p = Player()
    p.press("YAYY")  # No Such Thing As A Fish
    still = p.image()
    p.wait(900)
    assert same(still, p.image())
    p.wait(1000)
    moved = p.image()
    assert not same(still, moved)
    assert same(still.crop((0, 0, W, 105)), moved.crop((0, 0, W, 105)))  # only the selected row


def test_pairing_and_forgetting() -> None:
    p = Player()
    p.press("YYAYA")
    p.wait(5000)
    if OUT:
        p.image().save(OUT / "pairing.png")
    p.press("A")
    p.wait(3500)
    if OUT:
        p.image().save(OUT / "paired.png")
    p.press("AYA")  # the earbuds, Forget: "No, keep" is selected first
    if OUT:
        p.image().save(OUT / "forget.png")
    p.press("A")
    assert p.number("fake_forgotten") == -2
    p.press("AYAYA")
    assert p.number("fake_forgotten") == 0


def test_every_path_survives_random_presses() -> None:
    import random
    random.seed(4)
    p = Player()
    for _ in range(6000):
        p.press(random.choice("AABXYYY+-"), random.choice((20, 20, 20, 700)))
    assert p.image().getbbox() and H


for name, test in list(globals().items()):
    if name.startswith("test_"):
        test()
        print(f"ok {name}")
print(f"all passed; at most {worst:.2%} of a screen differs from its design")

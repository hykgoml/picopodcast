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


SOUND_BARS = 8  # in ui_setting_t


def test_sound_bars() -> None:
    p = Player()
    p.press("YAAA")
    p.lib.fake_position(1052000, 2500000)
    p.wait(60)
    check(p, "bars")
    before = p.draws
    p.wait(2000)
    assert 12 <= p.draws - before <= 50  # they move
    p.press("A")
    p.lib.fake_position(4652000, 6100000)
    p.wait(60)
    check(p, "bars_paused")
    before = p.draws
    p.wait(2000)
    assert p.draws == before  # nothing to draw
    p.idle(DARK + 1000)
    p.lib.fake_toggle()  # from the earbuds, with the screen dark
    before = p.draws
    p.wait(2000)
    assert not p.awake and p.draws == before


DARK = 20 * 60000  # without a button press


def test_splash() -> None:
    p = Player()
    home = p.image()
    p.lib.fake_splash(1000)
    p.wait(40)
    assert not same(p.image(), home)
    p.wait(1460)
    check(p, "splash")
    before, draws = p.image(), p.draws
    p.wait(400)
    assert not same(p.image(), before) and 8 <= p.draws - draws <= 11  # it moves
    p.wait(700)
    assert same(p.image(), home)
    p.lib.fake_splash(4000)  # a slow card
    p.wait(3900)
    assert not same(p.image(), home)
    p.wait(200)
    assert same(p.image(), home)
    p.lib.fake_splash(999999)  # a card that never answers
    p.wait(6100)
    assert same(p.image(), home)
    p.lib.fake_splash(1000)
    p.wait(100)
    p.press("Y")  # any button skips it, and does nothing else
    assert same(p.image(), home)


def test_logo_shortcut_draws_the_same() -> None:
    p = Player()
    for ms in range(0, 3000, 70):
        p.lib.logo_draw(ms, ms < 1500, ms > 0)
        quick = p.image()
        p.lib.logo_draw(ms, ms < 1500, False)
        assert same(quick, p.image()), ms


def test_rest() -> None:
    p = Player()
    p.press("Y")
    before = p.image()
    p.wait(59000)
    assert same(p.image(), before)
    p.wait(1100)
    assert p.awake and not same(p.image(), before)
    moving = p.image()
    p.wait(200)
    assert not same(p.image(), moving)
    volume = p.volume
    p.press("-")
    assert p.volume < volume and not same(p.image(), before)  # volume does not disturb it
    p.press("A")
    p.wait(2600)  # the note about the volume goes
    assert p.awake and same(p.image(), before)
    p.idle(DARK + 1000)
    assert not p.awake
    p.press("A")
    assert p.awake and same(p.image(), before)
    p.lib.ui_load_setting(4, 0)  # never turn the screen off
    p.idle(2 * DARK)
    assert same(p.image(), before)


def test_connect_to_mac() -> None:
    p = Player()
    home = p.image()
    p.press("XA")  # the last row
    p.wait(60)
    check(p, "mac_waiting")
    p.press("B")  # the Mac has not touched it, so it can end at once
    p.wait(60)
    assert same(p.image(), home)
    p.lib.fake_mac(True, True, 0)  # started some other way
    p.wait(60)
    check(p, "mac_ready")
    p.lib.fake_mac(True, True, 1300 * 1024)
    p.wait(60)
    check(p, "mac_copying")
    p.wait(400000)
    assert p.awake and not same(p.image(), home)  # the screen stays on
    p.press("B")  # only a warning
    p.wait(3000)
    assert not same(p.image(), home)
    p.press("BB")
    p.wait(60)
    assert same(p.image(), home)


def test_designs() -> None:
    p = Player()
    p.lib.ui_load_setting(SOUND_BARS, 0)  # the big clock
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
    p.press("BBBBYYA")  # back home, then Earbuds (Podcasts is selected on return)
    check(p, "earbuds")
    p.press("BYAYY")
    check(p, "settings")


def test_books() -> None:
    p = Player()
    check(p, "home")
    p.press("YYA")
    check(p, "shelves")
    p.press("YA")
    check(p, "series")
    p.press("YA")
    check(p, "book")
    p.press("YA")  # opens at the chapter it is in
    check(p, "book_chapters")
    p.press("BXA")
    p.wait(3000)
    check(p, "book_playing")
    before = p.image()
    p.press("X", 3000)  # held: the next chapter, once, and no change of volume
    after = p.image()
    p.press("Y", 3000)
    assert not same(before, after) and p.volume == 70 and p.number("fake_skips") == 0
    p.press("XY")
    assert p.number("fake_skips") == 2


def test_book_ends() -> None:
    p = Player()
    p.press("YYAYAYA")
    p.press("A")
    p.lib.fake_book_over()
    p.wait(60)
    check(p, "book_over")
    p.press("A")  # the next in the series
    p.press("B")
    p.wait(60)
    third = p.image()
    p.press("AA")
    p.lib.fake_book_over()  # the last one: nothing follows
    p.wait(60)
    p.press("B")
    p.press("B")
    p.press("A")
    assert not same(third, p.image())
    p.press("YYA")
    check(p, "restart")


def test_book_before_its_files_are_read() -> None:
    p = Player()
    p.lib.fake_files(False)
    p.press("YYAYAYA")
    without = p.image()
    p.press("YA")
    p.lib.fake_files(True)
    p.wait(60)
    check(p, "book_chapters")  # finds its place once they arrive
    p.press("BX")
    assert not same(p.image(), without)
    check(p, "book")


def test_player_info() -> None:
    p = Player()
    p.lib.fake_counted(43)
    p.press("YYYYAX")  # Settings, last row
    before = p.image()
    p.press("A")
    counting = p.image()
    p.lib.fake_counted(100)
    p.wait(60)
    assert not same(counting, p.image())
    check(p, "info")
    draws = p.draws
    p.wait(2000)
    assert p.draws == draws
    p.press("AXYB")  # only Back does anything
    assert same(p.image(), before)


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
    p.idle(DARK + 1000)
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
    p.idle(DARK - 2000)
    assert p.awake and not same(before, p.image())  # the logo
    p.idle(3000)
    assert not p.awake
    p.press("A")
    assert p.awake and same(before, p.image())


SCREEN_PLAYING = 9  # in ui_setting_t


def test_screen_while_playing() -> None:
    p = Player()
    bright = p.lib.ui_brightness
    p.press("YAAA")
    p.lib.fake_position(0, 6100000)
    p.wait(40000)
    assert bright() == 75  # stays on unless told otherwise
    p.lib.ui_load_setting(SCREEN_PLAYING, 1)
    p.wait(100)
    assert p.awake and bright() == 10
    p.press("X")  # works at once
    assert bright() == 75 and p.number("fake_skips") == 1
    p.wait(29000)
    assert bright() == 75
    p.wait(1500)
    assert bright() == 10
    p.lib.fake_toggle()  # paused from the earbuds
    p.wait(100)
    assert bright() == 75
    p.lib.fake_toggle()
    p.lib.ui_load_setting(SCREEN_PLAYING, 2)
    p.wait(29000)
    assert p.awake
    p.wait(1500)
    assert not p.awake and bright() == 0
    draws = p.draws
    p.wait(5000)
    assert p.draws == draws
    p.press("+")
    assert not p.awake and p.volume == 75
    p.press("X")
    assert p.awake and p.number("fake_skips") == 1  # only woke it
    p.wait(31000)
    assert not p.awake
    p.press("A")
    p.press("A")  # paused: the logo as usual, not dark
    p.wait(31000)
    assert p.awake


def test_playing_press_that_wakes_does_not_skip() -> None:
    p = Player()
    p.press("YAAA")
    p.lib.fake_position(0, 6100000)
    p.idle(DARK + 1000)
    assert p.awake  # playing counts as use
    playing = p.image()
    p.lib.fake_toggle()
    p.wait(59000)
    paused = p.image()
    p.wait(2000)
    assert not same(paused, p.image())  # the logo, a minute after it stopped
    p.lib.fake_toggle()
    p.wait(1000)
    assert same(playing.crop((0, 0, W, 80)), p.image().crop((0, 0, W, 80)))  # back, as it plays again
    p.lib.fake_toggle()
    p.idle(DARK + 1000)
    p.lib.fake_toggle()
    assert not p.awake
    p.press("X")
    assert p.awake and p.number("fake_skips") == 0
    p.press("X")
    assert p.number("fake_skips") == 1


def test_lists_wrap_and_repeat() -> None:
    p = Player()
    top = p.image()
    p.press("YYYYYY")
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
    p.press("YYYAYA")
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

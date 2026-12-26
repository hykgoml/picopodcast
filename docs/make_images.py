"""Makes the pictures for the README, with a made-up library. From the mac folder:

uv run --with pillow python ../docs/make_images.py

Needs Google Chrome, which turns the terminal pictures into PNG files.
"""

import asyncio
import re
import subprocess
import tempfile
from pathlib import Path

import httpx
from PIL import Image
from podsync.banner import Step
from podsync.feeds import Feed, FeedItem
from podsync.library import Library
from podsync.models import Book, Chapter
from podsync.naming import BOOK_ENDINGS, book_id, book_stem
from podsync.service import Service
from podsync.tui import PodsyncApp

HERE = Path(__file__).parent
OUT = HERE / "images"
SCREENS = HERE.parent / "firmware/tests/screens"
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"

SHOWS = {
    "The Slow Train": ["Night Ferry to Nowhere", "A Station Without a Town", "The Last Dining Car", "Points and Signals"],
    "Kitchen Chemistry": ["Why Bread Rises", "Salt, Fat and Time", "The Perfect Egg, Again", "Caramel Is a Crime Scene"],
    "Tiny Computers": ["Blink and You Miss It", "A Radio in Your Pocket", "Soldering for the Nervous", "Two Cores, One Song"],
    "Lost Maps": ["The Island That Moved", "Here Be Paperwork", "North Is an Opinion", "The Surveyor's Dog"],
    "Night Garden": ["Moths", "What Owls Hear", "Frost", "The Four O'Clock Flower"],
}
BOOKS = [
    ("The Clockmaker's Map", "The Lantern Road", "1", 38400, 0, True),
    ("A Harbor of Glass", "The Lantern Road", "2", 45900, 26100, False),
    ("The Winter Engine", "The Lantern Road", "3", 52200, 0, False),
    ("How to Fold a River", None, None, 27000, 0, False),
]


def fill(library: Library, cache: Path) -> None:
    for s, (title, names) in enumerate(SHOWS.items()):
        show = library.save_feed(f"https://example.com/{s}", Feed(title, [
            FeedItem(f"{s}-{n}", name, f"https://example.com/{s}-{n}.mp3", f"2026-12-{20 - n * 7 + s % 3:02}" if n < 3 else "2026-11-28",
                     1000 - n, 1500 + 420 * ((s + n) % 5)) for n, name in enumerate(names)]))
        if s == 0:
            first, second = library.episodes(show.id)[:2]
            library.save_progress([(first.id, 640, False), (second.id, 0, True)])
    (cache / "books").mkdir(parents=True)
    for title, series, number, seconds, position, finished in BOOKS:
        id = book_id(title, "Ida Marlow", seconds)
        library.add_book(Book(id, title, "Ida Marlow", "Tom Reed", series, number, f"/Audiobooks/{title}.m4b",
                              book_stem(title, id), seconds, (Chapter("Chapter 1", 0),)))
        library.want_books([id], not finished)
        library.save_book_places([(id, library.book(id).mark, position, finished)])
        for ending in BOOK_ENDINGS:  # already converted
            (cache / "books" / f"{id}.{ending}").write_bytes(b"0")


def png(svg: str, name: str) -> None:
    width, height = (round(float(n)) for n in re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', svg).groups())
    with tempfile.TemporaryDirectory() as folder:
        page = Path(folder) / "page.html"
        page.write_text(f'<style>body{{margin:0}}svg{{display:block;width:{width}px}}</style>{svg}')
        subprocess.run([CHROME, "--headless", f"--user-data-dir={folder}/chrome", "--hide-scrollbars",
                        "--default-background-color=00000000", f"--window-size={width},{height}", "--virtual-time-budget=5000",
                        f"--screenshot={OUT / name}.png", page.as_uri()], check=True, capture_output=True, timeout=60)


async def terminal() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        library = Library(root / "library.db")
        fill(library, root / "cache")
        library.set_meta("capacity", str(31_200_000_000))
        service = Service(library, httpx.Client(), root / "cache", root)
        service.check_player = lambda: (True, 29_900_000_000, False)  # a pretend card, not this Mac's disk
        app = PodsyncApp(service)
        async with app.run_test(size=(112, 26)) as pilot:
            async def shoot(name: str) -> None:
                await pilot.pause(0.4)
                png(app.export_screenshot(title="podsync"), name)

            await pilot.pause(0.5)
            await shoot("podsync-choose")
            await pilot.press("2")
            await shoot("podsync-books")
            await pilot.press("4")
            await shoot("podsync-settings")
            await pilot.press("1")
            app.banner.work("SYNCING", "Do not unplug the player")
            app.banner.report(Step("Book 1 of 3: A Harbor of Glass", "Copying to the player", 131e6, 367e6, True))
            await shoot("podsync-syncing")


def sheet(name: str, *screens: str) -> None:
    """Player screens side by side, twice their size."""
    gap = 24
    image = Image.new("RGBA", (len(screens) * (640 + gap) - gap, 480), (0, 0, 0, 0))
    for i, screen in enumerate(screens):
        image.paste(Image.open(SCREENS / f"{screen}.png").convert("RGB").resize((640, 480), Image.NEAREST), (i * (640 + gap), 0))
    image.save(OUT / f"{name}.png", optimize=True)


OUT.mkdir(exist_ok=True)
sheet("player-podcasts", "home", "episodes", "bars")
sheet("player-books", "series", "book", "book_playing")
sheet("player-more", "book_chapters", "mac_copying", "info")
asyncio.run(terminal())

import subprocess
import threading

import pytest

from podsync.feeds import Feed, FeedItem
from podsync.library import Library


@pytest.fixture
def stop():
    return threading.Event()


@pytest.fixture
def library():
    return Library(":memory:")


@pytest.fixture(scope="session")
def tone(tmp_path_factory):
    """Two seconds of stereo audio in a format the player does not use."""
    path = tmp_path_factory.mktemp("tone") / "tone.wav"
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "sine=frequency=440:duration=2",
                    "-ac", "2", "-ar", "48000", str(path)], check=True)
    return path.read_bytes()


def make_feed(title="Show", *names):
    return Feed(title, [FeedItem(n, f"Title {n}", f"https://x/{n}.mp3", "2026-01-01", i + 1)
                        for i, n in enumerate(names)])

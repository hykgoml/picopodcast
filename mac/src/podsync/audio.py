"""Downloads episodes and converts them to the player's one audio format."""

import os
import shutil
import subprocess
import threading
import time
from collections.abc import Callable, Collection
from pathlib import Path

import httpx

from .feeds import describe
from .models import Episode

BYTES_PER_SECOND = 8000  # 64 kbps
CONVERT_TIMEOUT_S = 1800


class AudioError(Exception):
    pass


class Stopped(Exception):
    """The user asked to stop."""


def ffmpeg_available() -> bool:
    return shutil.which("ffmpeg") is not None


def cached_path(cache: Path, episode_id: str) -> Path:
    return cache / f"{episode_id}.mp3"


def prepare(client: httpx.Client, episode: Episode, show_title: str, cache: Path,
            stop: threading.Event, report: Callable[[str], None] = lambda text: None) -> Path:
    """Return the converted file, downloading and converting it if needed."""
    target = cached_path(cache, episode.id)
    if target.exists():
        return target
    cache.mkdir(parents=True, exist_ok=True)
    source = cache / f"{episode.id}.download"
    partial = cache / f"{episode.id}.converting"
    try:
        _download(client, episode.url, source, stop, report)
        report("converting")
        _convert(source, partial, episode, show_title, stop)
        os.replace(partial, target)
    except OSError as error:
        raise AudioError(f"Could not save audio: {error.strerror}") from None
    finally:
        source.unlink(missing_ok=True)
        partial.unlink(missing_ok=True)
    return target


def _download(client, url, target, stop, report) -> None:
    try:
        with client.stream("GET", url) as response, open(target, "wb") as file:
            response.raise_for_status()
            total = int(response.headers.get("content-length") or 0)
            shown = -1
            for chunk in response.iter_bytes(256 * 1024):
                if stop.is_set():
                    raise Stopped
                file.write(chunk)
                percent = min(100, response.num_bytes_downloaded * 100 // total) if total else 0
                if percent // 5 != shown:
                    shown = percent // 5
                    report(f"downloading {percent}%" if total else "downloading")
    except (httpx.HTTPError, httpx.InvalidURL) as error:
        raise AudioError(describe(error)) from None
    except ValueError:
        raise AudioError("The server sent an unreadable reply") from None


def _convert(source, target, episode, show_title, stop) -> None:
    command = [
        "ffmpeg", "-nostdin", "-v", "error", "-y",
        # The download is untrusted: never let it make ffmpeg open a URL.
        "-protocol_whitelist", "file,pipe", "-i", f"file:{source}",
        "-map", "0:a:0", "-vn", "-ac", "1", "-ar", "44100", "-c:a", "libmp3lame", "-b:a", "64k",
        "-map_metadata", "-1", "-map_chapters", "-1", "-id3v2_version", "3",
        "-metadata", f"title={episode.title}",
        "-metadata", f"artist={show_title}", "-metadata", f"album={show_title}",
        "-metadata", f"date={episode.published or ''}",
        "-f", "mp3", f"file:{target}",
    ]
    if not run(command, stop.is_set, CONVERT_TIMEOUT_S) or not target.exists() or target.stat().st_size == 0:
        raise AudioError("This episode's audio could not be converted")


def run(command: list[str], stopped: Callable[[], bool], timeout: float,
        tick: Callable[[], None] = lambda: None) -> bool:
    """Run ffmpeg, calling tick now and then. Returns whether it worked."""
    try:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL)
    except FileNotFoundError:
        raise AudioError("ffmpeg is not installed") from None
    deadline = time.monotonic() + timeout
    try:
        while True:
            try:
                return process.wait(0.2) == 0
            except subprocess.TimeoutExpired:
                if stopped():
                    raise Stopped from None
                if time.monotonic() > deadline:
                    raise AudioError("Conversion took too long") from None
                tick()
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()


def prune_cache(cache: Path, wanted: Collection[str]) -> None:
    """Delete converted files that are no longer wanted."""
    for path in cache.glob("*.mp3"):
        if path.stem not in wanted:
            path.unlink(missing_ok=True)

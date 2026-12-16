import json
import subprocess

import httpx
import pytest

from podsync import audio
from podsync.models import Episode

EPISODE = Episode("ab" * 8, "s", "Títle = 1; x", "https://x/1?token=SECRET", "f.mp3", "2026-12-14")


def client(handler):
    return httpx.Client(transport=httpx.MockTransport(handler))


def serve(content):
    return client(lambda r: httpx.Response(200, content=content))


def test_converts_to_player_format(tone, tmp_path, stop):
    messages = []
    path = audio.prepare(serve(tone), EPISODE, "My Show", tmp_path, stop, messages.append)
    info = json.loads(subprocess.check_output(
        ["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", path]))
    stream, = info["streams"]
    assert (stream["codec_name"], stream["channels"], stream["sample_rate"], stream["bit_rate"]) \
        == ("mp3", 1, "44100", "64000")
    assert float(info["format"]["duration"]) == pytest.approx(2, abs=0.1)
    tags = info["format"]["tags"]
    assert (tags["title"], tags["artist"], tags["album"]) == ("Títle = 1; x", "My Show", "My Show")
    assert tags["date"].startswith("2026")
    assert path.read_bytes()[:4] == b"ID3\x03"
    assert "converting" in messages and any("downloading" in m for m in messages)
    assert [p.name for p in tmp_path.iterdir()] == [path.name]


def test_cached_file_is_reused(tmp_path, stop):
    path = audio.cached_path(tmp_path, EPISODE.id)
    path.write_bytes(b"done")
    assert audio.prepare(client(lambda r: pytest.fail("downloaded")), EPISODE, "S", tmp_path, stop) == path


PLAYLIST = b"#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXTINF:1,\nhttp://127.0.0.1:9/x.ts\n#EXT-X-ENDLIST\n"


@pytest.mark.parametrize("content", [b"not audio", b"", PLAYLIST])
def test_bad_audio_leaves_nothing_behind(content, tmp_path, stop):
    with pytest.raises(audio.AudioError):
        audio.prepare(serve(content), EPISODE, "S", tmp_path, stop)
    assert list(tmp_path.iterdir()) == []


def test_download_error_hides_url(tmp_path, stop):
    with pytest.raises(audio.AudioError) as caught:
        audio.prepare(client(lambda r: httpx.Response(403)), EPISODE, "S", tmp_path, stop)
    assert str(caught.value) == "Server returned HTTP 403"
    assert list(tmp_path.iterdir()) == []


def test_stop(tone, tmp_path, stop):
    stop.set()
    with pytest.raises(audio.Stopped):
        audio.prepare(serve(tone), EPISODE, "S", tmp_path, stop)
    assert list(tmp_path.iterdir()) == []


def test_prune(tmp_path):
    (tmp_path / "a.mp3").touch()
    (tmp_path / "b.mp3").touch()
    audio.prune_cache(tmp_path, {"a"})
    assert [p.name for p in tmp_path.iterdir()] == ["a.mp3"]

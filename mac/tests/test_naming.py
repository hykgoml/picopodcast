import hashlib

import pytest

from podsync.naming import episode_filename, episode_id, safe_title, short_id, show_id


def test_ids_follow_the_spec():
    assert show_id("u") == hashlib.sha256(b"u").hexdigest()[:16]
    assert episode_id("u", "g") == hashlib.sha256(b"u\ng").hexdigest()[:16]


@pytest.mark.parametrize("title,expected", [
    ('A/B: "C"?', "A B C"),
    ("Café", "Cafe"),
    ("  ..hidden.. ", "hidden"),
    ("日本語", "Show"),
    ("", "Show"),
    ("x" * 200, "x" * 80),
    ("a\n\tb", "a b"),
    ("../../etc", "etc"),
])
def test_safe_title(title, expected):
    assert safe_title(title, "Show") == expected


def test_cut_title_has_no_trailing_space():
    assert safe_title("x" * 79 + " yz", "Show") == "x" * 79


def test_episode_filename_round_trip():
    name = episode_filename("2026-12-14", "Episode 120", "fedcba9876543210")
    assert name == "2026-12-14 Episode 120 [fedcba98].mp3"
    assert short_id(name) == "fedcba98"
    assert episode_filename(None, "", "fedcba9876543210") == "Episode [fedcba98].mp3"


@pytest.mark.parametrize("name", [
    "song.mp3", "x [fedcba98].mp3.part", "x [FEDCBA98].mp3", "._x [fedcba98].mp3", "[fedcba98].mp3",
])
def test_unmanaged_names(name):
    assert short_id(name) is None

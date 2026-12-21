import json

import pytest

from podsync.card import Card, CardError
from podsync.settings import BY_KEY, SETTINGS, Settings


def test_defaults_are_choices():
    assert all(s.default in s.choices for s in SETTINGS)


def test_text():
    assert [BY_KEY["status_light"].text(v) for v in (0, 1, 2)] == ["Off", "Low", "High"]
    assert BY_KEY["screen_timeout_s"].text(0) == "Never" and BY_KEY["autoplay"].text(True) == "On"


def test_change_stops_at_the_ends(library):
    settings = Settings(library)
    for _ in range(20):
        settings.change("max_volume", 1)
    assert settings.values()["max_volume"] == 100
    settings.change("autoplay", -1)
    assert settings.values()["autoplay"] is False
    settings.restore_defaults()
    assert settings.values()["max_volume"] == 80


def test_invalid_saved_values_fall_back(library):
    library.set_meta("settings", json.dumps({"max_volume": 999, "autoplay": 1, "brightness": 50}))
    values = Settings(library).values()
    assert (values["max_volume"], values["autoplay"], values["brightness"]) == (80, True, 50)


def test_sent_tracks_changes(library):
    settings = Settings(library)
    assert not settings.sent
    settings.mark_sent()
    assert settings.sent
    settings.request("forget_headphones")
    assert not settings.sent and settings.requests()["forget_headphones"] == 1


def test_adopting_never_lowers_counters(library):
    settings = Settings(library)
    settings.request("clear_progress")
    settings.adopt({"settings": {"brightness": 25}, "requests": {"forget_headphones": 4, "clear_progress": 0}})
    assert settings.requests() == {"pair_headphones": 0, "forget_headphones": 4, "clear_progress": 1}
    assert settings.values()["brightness"] == 25
    settings.adopt({"settings": 5, "requests": "junk"})
    settings.adopt(None)
    assert settings.requests()["forget_headphones"] == 4


def test_card_file(tmp_path, library):
    card = Card(tmp_path)
    card.write_settings(Settings(library).payload())
    data = json.loads((tmp_path / "podcasts/settings.json").read_text())
    assert data["version"] == 1 and data["settings"]["skip_forward_s"] == 30
    (tmp_path / "podcasts/settings.json").write_text('{"version": 9}')
    with pytest.raises(CardError):
        card.write_settings({})

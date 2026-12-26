"""Player settings and reset requests, kept here and sent to the card.

A reset that only the player can carry out is sent as a counter. The player
remembers the last number it acted on, and acts once when it sees a new one.
"""

import json
from dataclasses import dataclass

from .library import Library

REQUESTS = ("pair_headphones", "forget_headphones", "clear_progress")


@dataclass(frozen=True)
class Setting:
    key: str
    label: str
    choices: tuple
    default: int | bool
    unit: str = ""
    zero: str = ""  # shown instead of 0
    names: tuple = ()  # shown instead of the numbers

    def text(self, value: int | bool) -> str:
        if isinstance(value, bool):
            return "On" if value else "Off"
        if self.names:
            return self.names[self.choices.index(value)]
        return self.zero if value == 0 and self.zero else f"{value}{self.unit}"


SETTINGS = (
    Setting("skip_back_s", "Skip back", (5, 10, 15, 30, 60), 15, " s"),
    Setting("skip_forward_s", "Skip forward", (10, 15, 30, 45, 60, 90), 30, " s"),
    Setting("max_volume", "Maximum volume", tuple(range(20, 101, 10)), 80, "%"),
    Setting("brightness", "Screen brightness", (10, 25, 50, 75, 100), 75, "%"),
    Setting("screen_timeout_s", "Logo appears after", (10, 15, 30, 60, 120, 0), 60, " s", "Never"),
    Setting("autoplay", "Play next episode automatically", (False, True), True),
    Setting("sleep_timer_min", "Sleep timer", (0, 1, 15, 30, 45, 60, 90), 0,
            names=("Off", "End of chapter", "15 min", "30 min", "45 min", "60 min", "90 min")),
    Setting("status_light", "Status light", (0, 1, 2), 1, names=("Off", "Low", "High")),
    Setting("sound_bars", "Sound bars while playing", (0, 1), 1, names=("Off", "On")),
    Setting("screen_while_playing", "Screen while playing", (0, 1, 2), 0,
            names=("Stays on", "Dims after 30 s", "Turns off after 30 s")),
)
BY_KEY = {setting.key: setting for setting in SETTINGS}


def _valid(setting: Setting, value) -> bool:
    return any(value == choice and type(value) is type(choice) for choice in setting.choices)


class Settings:
    def __init__(self, library: Library):
        self._library = library

    def _load(self, name: str) -> dict:
        data = json.loads(self._library.get_meta(name) or "{}")
        return data if isinstance(data, dict) else {}

    def values(self) -> dict[str, int | bool]:
        saved = self._load("settings")
        return {s.key: saved[s.key] if _valid(s, saved.get(s.key)) else s.default for s in SETTINGS}

    def requests(self) -> dict[str, int]:
        saved = self._load("requests")
        return {name: saved.get(name, 0) for name in REQUESTS}

    def change(self, key: str, step: int) -> None:
        """Move a setting to its next or previous choice, stopping at the ends."""
        choices, values = BY_KEY[key].choices, self.values()
        position = choices.index(values[key]) + step
        values[key] = choices[max(0, min(len(choices) - 1, position))]
        self._library.set_meta("settings", json.dumps(values))

    def restore_defaults(self) -> None:
        self._library.set_meta("settings", "{}")

    def request(self, name: str) -> None:
        requests = self.requests()
        requests[name] += 1
        self._library.set_meta("requests", json.dumps(requests))

    def adopt(self, data: dict | None) -> None:
        """Continue from what a card already holds, so its counters never go backwards."""
        if not data:
            return
        theirs = data.get("requests") if isinstance(data.get("requests"), dict) else {}
        ours = self.requests()
        merged = {name: max(ours[name], theirs[name]) if type(theirs.get(name)) is int else ours[name]
                  for name in REQUESTS}
        self._library.set_meta("requests", json.dumps(merged))
        if self._library.get_meta("settings") is None and isinstance(data.get("settings"), dict):
            self._library.set_meta("settings", json.dumps(data["settings"]))

    def payload(self) -> dict:
        return {"settings": self.values(), "requests": self.requests()}

    @property
    def sent(self) -> bool:
        return self._library.get_meta("settings_sent") == json.dumps(self.payload())

    def mark_sent(self) -> None:
        self._library.set_meta("settings_sent", json.dumps(self.payload()))

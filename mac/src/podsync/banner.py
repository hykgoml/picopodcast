"""The large panel at the top of the app that shows what it is doing."""

import time
from collections import deque

from rich.text import Text
from textual.widgets import Static

from .display import shorten, size_text

SPINNER = "⠋⠙⠹⠸⠼⠴⠦⠧⠇⠏"
QUIET_S = 0.4  # short jobs are over before the panel shows
RATE_OVER_S = 15


class Step(str):
    """A line about what is happening now, with how far along the whole of it is."""

    def __new__(cls, text: str, heading: str, done: float, total: float, in_bytes: bool = False):
        step = super().__new__(cls, text)
        step.heading, step.done, step.total, step.in_bytes = heading, done, total, in_bytes
        return step


def time_left(seconds: float) -> str:
    if seconds < 50:
        return "less than a minute left"
    minutes = round(seconds / 60)
    return f"about {minutes} min left" if minutes < 90 else f"about {minutes / 60:.1f} hours left"


class Banner(Static):
    DEFAULT_CSS = """
    Banner { display: none; height: 5; padding: 0 2; border: heavy $accent; background: $primary 40%; }
    Banner.working, Banner.converting, Banner.waiting, Banner.done, Banner.failed { display: block; }
    Banner.converting { border: heavy $secondary; background: $secondary 25%; }
    Banner.waiting { border: heavy $warning; background: $warning 30%; }
    Banner.done { border: heavy $success; background: $success 30%; }
    Banner.failed { border: heavy $error; background: $error 30%; }
    """
    STATES = ("working", "converting", "waiting", "done", "failed")

    def __init__(self, **options):
        super().__init__("", markup=False, **options)
        self.state = ""
        self.title, self.note, self.lines = "", "", ("", "")
        self.step: str = ""
        self.began = 0.0
        self.quiet = False
        self.samples: deque[tuple[float, float]] = deque()

    def on_mount(self) -> None:
        self.set_interval(0.1, self.tick)

    def _enter(self, state: str) -> None:
        self.state = state
        self.tick()

    # What the app calls

    def work(self, title: str, note: str = "", quiet: bool = False) -> None:
        """Something started. Quiet jobs only show if they take a while."""
        self.title, self.note, self.step, self.quiet = title, note, "", quiet
        self.began = time.monotonic()
        self.samples.clear()
        self._enter("working")

    def report(self, step: str) -> None:
        if isinstance(step, Step):
            now = time.monotonic()
            if self.samples and (step.done < self.samples[-1][1] or step.heading != getattr(self.step, "heading", "")):
                self.samples.clear()
            self.samples.append((now, step.done))
            while now - self.samples[0][0] > RATE_OVER_S and len(self.samples) > 2:
                self.samples.popleft()
        self.step = step

    def convert(self, title: str, detail: str, part: float) -> None:
        """Work in the background, shown only when there is nothing more important."""
        if self.state in ("", "converting"):
            self.title, self.step = title, Step(detail, "", part, 1)
            if not self.state:
                self._enter("converting")

    def show(self, state: str, title: str, first: str = "", second: str = "") -> None:
        """Something that stays until the next job or until it is cleared."""
        self.title, self.lines = title, (first, second)
        self._enter(state)

    def clear(self) -> None:
        self._enter("")

    # Drawing

    def tick(self) -> None:
        hidden = self.state == "working" and self.quiet and time.monotonic() - self.began < QUIET_S
        for state in self.STATES:
            self.set_class(state == self.state and not hidden, state)
        if self.state and not hidden:
            self.update(self.picture(max(20, (self.size.width or 80))))

    def picture(self, width: int) -> Text:
        if self.state in ("working", "converting"):
            spin = SPINNER[int(time.monotonic() * 10) % len(SPINNER)]
            heading = getattr(self.step, "heading", "")
            title = f"{spin} {self.title}" + (f" · {heading}" if heading else "")
            note = self.note if self.state == "working" and len(title) + len(self.note) + 3 <= width else ""
            return Text("\n").join([
                Text(title.ljust(width - len(note)) + note, style="bold", no_wrap=True, overflow="ellipsis"),
                self.bar(width), Text(self.detail(width), no_wrap=True, overflow="ellipsis")])
        return Text("\n").join([Text(self.title, style="bold", no_wrap=True, overflow="ellipsis"),
                                *(Text(line, no_wrap=True, overflow="ellipsis") for line in self.lines)])

    def bar(self, width: int) -> Text:
        room = width - 6
        if isinstance(self.step, Step) and self.step.total:
            part = min(1.0, self.step.done / self.step.total)
            full = int(room * part)
            return Text("█" * full + "░" * (room - full) + f" {int(part * 100):>3}%")
        at = int(time.monotonic() * 20) % room  # a light running along, when there is nothing to count
        return Text("".join("█" if (i - at) % room < 8 else "░" for i in range(room)))

    def detail(self, width: int) -> str:
        if not (isinstance(self.step, Step) and self.step.in_bytes):
            return shorten(str(self.step), width)
        text = f"{size_text(self.step.done)} of {size_text(self.step.total)}"
        (first, start), (last, end) = self.samples[0], self.samples[-1]
        if last - first > 2 and end > start:
            rate = (end - start) / (last - first)
            text += f" · {rate / 1e6:.1f} MB/s · {time_left((self.step.total - end) / rate)}"
        return shorten(str(self.step), max(10, width - len(text) - 3)) + " · " + text

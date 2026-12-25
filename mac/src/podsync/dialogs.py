"""Windows that open over the main screen."""

import re
import shlex
from pathlib import Path

from rich.text import Text
from textual import on, work
from textual.app import ComposeResult
from textual.containers import Horizontal, Vertical, VerticalScroll
from textual.screen import ModalScreen
from textual.widgets import Button, Input, Label, OptionList, SelectionList, Static
from textual.widgets.option_list import Option
from textual.widgets.selection_list import Selection

from .feeds import FeedError, clean
from .models import Book
from .service import Service


class ConfirmScreen(ModalScreen[bool]):
    BINDINGS = [("y", "answer(True)", "Yes"), ("n,escape", "answer(False)", "No")]

    def __init__(self, text: str, yes: str):
        super().__init__()
        self.text, self.yes = text, yes

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            with VerticalScroll():
                yield Static(self.text, markup=False)
            with Horizontal(classes="buttons"):
                yield Button(f"{self.yes} (y)", id="yes", variant="primary")
                yield Button("Cancel (n)", id="no")

    def action_answer(self, answer: bool) -> None:
        self.dismiss(answer)

    @on(Button.Pressed)
    def pressed(self, event: Button.Pressed) -> None:
        self.dismiss(event.button.id == "yes")


class ChooseScreen(ModalScreen[int | None]):
    BINDINGS = [("escape", "dismiss(None)", "Cancel")]

    def __init__(self, title: str, choices: list[str]):
        super().__init__()
        self.heading, self.choices = title, choices

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            yield Label(self.heading, markup=False)
            yield OptionList(*self.choices, markup=False)

    @on(OptionList.OptionSelected)
    def selected(self, event: OptionList.OptionSelected) -> None:
        self.dismiss(event.option_index)


class AddScreen(ModalScreen[str | Path | None]):
    """Returns a feed address or the path of an OPML file."""

    BINDINGS = [("escape", "dismiss(None)", "Cancel")]

    def __init__(self, service: Service):
        super().__init__()
        self.service = service
        self.results = []

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            yield Label("Add a podcast")
            yield Input(placeholder="Name to search for, feed address, or path to an .opml file")
            yield Static("", id="add-message", markup=False)
            yield OptionList(markup=False)

    @on(Input.Submitted)
    def submitted(self, event: Input.Submitted) -> None:
        text = event.value.strip()
        if not text:
            return
        path = Path(text.strip("'\""))
        if text.startswith("~/"):
            path = path.expanduser()
        if "://" in text:
            self.dismiss(text)
        elif path.suffix.lower() in (".opml", ".xml"):
            if path.is_file():
                self.dismiss(path)
            else:
                self.message("There is no file at that path")
        else:
            self.message("Searching...")
            self.search(text)

    def message(self, text: str) -> None:
        self.query_one("#add-message", Static).update(text)

    @work(thread=True, exclusive=True)
    def search(self, term: str) -> None:
        try:
            results, message = self.service.search(term), ""
        except FeedError as error:
            results, message = [], str(error)
        self.app.call_from_thread(self.show_results, results, message or ("" if results else "Nothing found"))

    def show_results(self, results, message: str) -> None:
        if not self.is_attached:
            return
        self.results = results
        self.message(message)
        options = self.query_one(OptionList)
        options.clear_options()
        options.add_options(Option(f"{r.title} - {r.author}" if r.author else r.title) for r in results)
        if results:
            options.highlighted = 0
            options.focus()

    @on(OptionList.OptionSelected)
    def selected(self, event: OptionList.OptionSelected) -> None:
        self.dismiss(self.results[event.option_index].feed_url)


class PickScreen(ModalScreen[list[int] | None]):
    """Choose any number of things to import."""

    BINDINGS = [("i", "import", "Import"), ("a", "all", "All"), ("n", "none", "None"),
                ("escape", "dismiss(None)", "Cancel")]

    def __init__(self, heading: str, choices: list[str], note: str = ""):
        super().__init__()
        self.heading, self.choices, self.note = heading, choices, note

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            yield Label(self.heading, markup=False)
            yield SelectionList(*(Selection(Text(c), n, True) for n, c in enumerate(self.choices)))
            if self.note:
                yield Static(self.note, markup=False)
            yield Static("space: select   a: all   n: none   i: import   esc: cancel", markup=False)

    def action_import(self) -> None:
        self.dismiss(sorted(self.query_one(SelectionList).selected))

    def action_all(self) -> None:
        self.query_one(SelectionList).select_all()

    def action_none(self) -> None:
        self.query_one(SelectionList).deselect_all()


def typed_path(text: str) -> Path | None:
    """The file or folder meant by typed text, or by one dragged in, which is quoted or has backslashes."""
    text = text.strip()
    try:
        words = shlex.split(text)
    except ValueError:  # an apostrophe in a name
        words = []
    for candidate in (text, *(words if len(words) == 1 else ())):
        path = Path(candidate)
        if candidate.startswith("~/"):
            path = path.expanduser()
        if candidate and path.exists():
            return path.absolute()
    return None


class BookPathScreen(ModalScreen[Path | None]):
    """Asks for an M4B file or a folder of them."""

    BINDINGS = [("escape", "dismiss(None)", "Cancel")]

    def __init__(self, last: str):
        super().__init__()
        self.last = last

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            yield Label("Import books")
            yield Input(self.last, placeholder="An .m4b file or a folder. You can drag one here from Finder.")
            yield Static("", id="path-message", markup=False)

    @on(Input.Submitted)
    def submitted(self, event: Input.Submitted) -> None:
        if path := typed_path(event.value):
            self.dismiss(path)
        elif event.value.strip():
            self.query_one("#path-message", Static).update("There is nothing at that path")


class EditBookScreen(ModalScreen[tuple | None]):
    """Returns title, author, narrator, series and number."""

    BINDINGS = [("escape", "dismiss(None)", "Cancel")]
    AUTO_FOCUS = "Input"
    CSS = """
    EditBookScreen Horizontal { height: 3; }
    EditBookScreen Horizontal Label { width: 10; padding: 1 0; }
    EditBookScreen Horizontal Input { width: 1fr; }
    """

    def __init__(self, book: Book):
        super().__init__()
        self.book = book

    def compose(self) -> ComposeResult:
        with VerticalScroll(classes="dialog"):
            for name in ("title", "author", "narrator", "series", "number"):
                with Horizontal():
                    yield Label(name.capitalize())
                    yield Input(getattr(self.book, name) or "", id=f"edit-{name}")
            yield Static("tab: next   enter: save   esc: cancel", id="edit-message", markup=False)

    @on(Input.Submitted)
    def save(self) -> None:
        title, author, narrator, series, number = (
            clean(self.query_one(f"#edit-{name}", Input).value, "")
            for name in ("title", "author", "narrator", "series", "number"))
        message = self.query_one("#edit-message", Static)
        if not title:
            message.update("The book needs a title")
        elif number and not re.fullmatch(r"[0-9]{1,4}(\.[0-9]{1,2})?", number):
            message.update("The number must be like 6 or 1.5, or empty")
        elif number and not series:
            message.update("A numbered book needs a series")
        else:
            self.dismiss((title, author, narrator, series or None, number or None))

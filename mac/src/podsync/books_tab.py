"""The Books tab. Its keys apply while something in it has the focus."""

from pathlib import Path

from rich.text import Text
from textual import on
from textual.app import ComposeResult
from textual.binding import Binding
from textual.containers import Horizontal, Vertical
from textual.widgets import DataTable, Input, Static

from . import book_files, books
from .audio import BYTES_PER_SECOND
from .dialogs import BookPathScreen, ConfirmScreen, EditBookScreen, PickScreen
from .display import duration_text, fill_table, selected_key, size_text, tick
from .models import Book
from .service import Service

ALL, SINGLE, SERIES = "all", "single", "series:"
SHOWN_UNREADABLE = 5


def state_text(book: Book, present: bool, percent: int | None, ready: bool) -> str:
    """present: on the player. percent: how far converting has got, if it is under way."""
    heard = "✓ finished" if book.finished else \
        f"▶ {min(99, book.position_s * 100 // book.duration_s)}%" if book.in_progress else "new"
    if present:
        return f"{heard}, on player" + ("" if book.wanted else ", to remove")
    if not book.wanted:
        return heard
    if percent is not None:
        return f"{heard}, converting {percent}%"
    if book.error:
        return f"! {book.error}"
    return f"{heard}, " + ("to add" if ready else "to convert")


def name_text(book: Book) -> str:
    parts = [f"{book.series} {book.number or ''}".strip()] if book.series else []
    return " - ".join(parts + [book.title])


def totals_text(shelf: list[Book]) -> str:
    wanted = [b for b in shelf if b.wanted]
    if not wanted:
        return f"{len(shelf)} books, none selected"
    return f"Selected: {len(wanted)} of {len(shelf)} books · {sum(b.duration_s for b in wanted) / 3600:.0f} h"


class BooksPane(Vertical):
    BINDINGS = [
        Binding("space", "toggle", "Tick"),
        Binding("a", "add", "Import"),
        Binding("e", "edit", "Edit"),
        Binding("f", "finish", "Finished"),
        Binding("u", "remove", "Remove"),
        Binding("slash", "filter", "Filter", key_display="/"),
        Binding("escape", "clear_filter", "Clear filter", show=False),
    ]

    def __init__(self, service: Service):
        super().__init__()
        self.service = service
        self.shelf: list[Book] = []
        self.converting: dict[str, int] = {}
        self.most = 0  # books in this round of converting

    def compose(self) -> ComposeResult:
        yield Input(id="book-filter", placeholder="Show only books containing...")
        with Horizontal():
            yield DataTable(id="shelves", cursor_type="row")
            yield DataTable(id="books", cursor_type="row")
        yield Static("", id="book-totals", markup=False)

    def on_mount(self) -> None:
        self.shelves = self.query_one("#shelves", DataTable)
        self.table = self.query_one("#books", DataTable)
        self.box = self.query_one("#book-filter", Input)
        self.shelves.border_title, self.table.border_title = "Series", "Books"
        self.shelves.add_columns("", "Books", "Series")
        self.table.add_columns("", "No.", "Length", "Space", "State", "Title", "Author")
        self.set_interval(1, self.check_converting)

    # Display

    def reload(self) -> None:
        """Redraw after a change to the books, and start or stop converting to match."""
        self.shelf = self.service.bookshelf()
        self.service.converter.wake()
        self.converting = self.service.converter.progress()
        self.redraw()
        self.app.books_changed()

    def check_converting(self) -> None:
        done, now = self.service.converter.take_done(), self.service.converter.progress()
        self.show_converting(now)
        if not done:
            if now != self.converting:
                self.converting = now
                self.redraw_books()
            return
        self.converting = now
        self.shelf = self.service.bookshelf()
        self.redraw()
        for book in self.shelf:
            if book.id in done and book.wanted:
                self.app.say(f"{book.title}: {book.error}" if book.error
                             else f"{book.title} is converted. Press s to copy it to the player.")

    def show_converting(self, now: dict[str, int]) -> None:
        left = self.service.converter.remaining() if now else 0
        if not left:
            self.most = 0
            if self.app.banner.state == "converting":
                self.app.banner.clear()
            return
        self.most = max(self.most, left)
        part = (self.most - left + sum(now.values()) / 100) / self.most
        titles = " · ".join(f"{b.title} {now[b.id]}%" for b in self.shelf if b.id in now)
        self.app.banner.convert(f"CONVERTING BOOKS · {left} left · leave podsync open", titles, part)

    def wanted_bytes(self) -> int:
        return sum(b.duration_s for b in self.shelf if b.wanted) * BYTES_PER_SECOND

    def redraw(self) -> None:
        shelves = [(ALL, "All books")] if self.shelf else []
        shelves += [(SERIES + name.casefold(), name) for name in books.series_names(self.shelf)]
        if len(shelves) > 1 and self.on_shelf(SINGLE):
            shelves.append((SINGLE, "Not in a series"))
        rows = []
        for key, name in shelves:
            inside = self.on_shelf(key)
            rows.append((key, (tick(all(b.wanted for b in inside)), str(len(inside)), Text(name))))
        fill_table(self.shelves, rows)
        self.redraw_books()
        self.redraw_totals()

    def redraw_totals(self) -> None:
        self.query_one("#book-totals", Static).update(
            totals_text(self.shelf) + self.app.room() if self.shelf
            else "Press a to import .m4b books from a file or folder")

    def redraw_books(self) -> None:
        text, present = self.box.value.casefold(), self.service.books_on_player()
        fill_table(self.table, [
            (b.id, (tick(b.wanted), b.number or "", duration_text(b.duration_s),
                    size_text(b.duration_s * BYTES_PER_SECOND),
                    Text(state_text(b, b.id in present, self.converting.get(b.id),
                                    book_files.ready(self.service.cache, b.id))), Text(b.title), Text(b.author)))
            for b in self.on_shelf(selected_key(self.shelves) or ALL)
            if text in f"{b.title}\n{b.author}\n{b.narrator}\n{b.series or ''}".casefold()])

    def on_shelf(self, key: str) -> list[Book]:
        if key == SINGLE:
            return [b for b in self.shelf if not b.series]
        if key.startswith(SERIES):
            return books.in_series(self.shelf, key.removeprefix(SERIES))
        return self.shelf

    @on(DataTable.RowHighlighted, "#shelves")
    def shelf_changed(self) -> None:
        self.table.move_cursor(row=0)
        self.redraw_books()

    def selected(self) -> Book | None:
        """The selected book, if the list of books has the focus."""
        book = self.service.library.book(selected_key(self.table) or "")
        if book and self.app.focused is self.table:
            return book
        if self.shelf:
            self.notify("Choose a book on the right first. Tab moves there.")
        return None

    # Keys

    def action_toggle(self) -> None:
        if self.app.focused is self.shelves:
            chosen = self.on_shelf(selected_key(self.shelves) or ALL)
        else:
            chosen = [book] if (book := self.selected()) else []
        self.service.library.want_books([b.id for b in chosen], not all(b.wanted for b in chosen))
        self.reload()

    def action_finish(self) -> None:
        if book := self.selected():
            self.service.library.finish_book(book.id, not book.finished)
            self.reload()

    def action_edit(self) -> None:
        if not (book := self.selected()):
            return

        def edited(values: tuple | None) -> None:
            if values:
                self.service.library.edit_book(book.id, *values)
                self.reload()
        self.app.push_screen(EditBookScreen(book), edited)

    def action_remove(self) -> None:
        if not (book := self.selected()):
            return

        def answered(yes: bool | None) -> None:
            if yes:
                self.service.library.remove_book(book.id)
                self.app.say(f"Removed {book.title}")
                self.reload()
        self.app.push_screen(ConfirmScreen(
            f"Remove {book.title} from your books?\n\nIt will be removed from the player at the next sync. "
            "The original file on this Mac is not touched, and importing it again brings back your place.", "Remove"), answered)

    def action_filter(self) -> None:
        self.box.add_class("open")
        self.box.focus()

    @on(Input.Changed, "#book-filter")
    def filter_changed(self) -> None:
        self.redraw_books()

    @on(Input.Submitted, "#book-filter")
    def filter_done(self) -> None:
        self.box.set_class(bool(self.box.value), "open")
        self.table.focus()

    def action_clear_filter(self) -> None:
        if self.app.banner.state in ("done", "failed"):
            self.app.banner.clear()
            return
        if self.box.has_class("open"):
            self.box.value = ""
            self.filter_done()

    # Importing

    def action_add(self) -> None:
        def chosen(path: Path | None) -> None:
            if path:
                self.service.library.set_meta("books_folder", str(path if path.is_dir() else path.parent))
                self.app.run_job(lambda report: self.service.find_books(path, report), self.choose,
                                 "LOOKING FOR BOOKS")
        self.app.push_screen(BookPathScreen(self.service.library.get_meta("books_folder") or ""), chosen)

    def choose(self, found: books.Found) -> None:
        self.service.converter.wake()  # a book whose file had moved may be ready to convert
        if self.app.dialog_open():
            return
        notes = []
        if found.known:
            notes.append(f"Already here: {found.known}")
        if found.copies:
            notes.append(f"Extra copies skipped: {found.copies}")
        bad = found.unreadable
        notes += [f"! {name}: {reason}" for name, reason in bad[:SHOWN_UNREADABLE]]
        if len(bad) > SHOWN_UNREADABLE:
            notes.append(f"! and {len(bad) - SHOWN_UNREADABLE} more")
        if not found.new:
            self.app.say("No new books found. " + "  ".join(notes))
            return

        def picked(numbers: list[int] | None) -> None:
            if numbers:
                self.service.add_books([found.new[n] for n in numbers])
                self.app.say(f"Imported {len(numbers)} books. Space ticks the ones you want on the player.")
                self.reload()
        self.app.push_screen(PickScreen(
            "Import these books", [f"{name_text(b)} ({duration_text(b.duration_s)})" for b in found.new],
            "\n".join(notes)), picked)

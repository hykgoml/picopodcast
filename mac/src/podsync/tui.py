"""The terminal interface. All slow work runs in worker threads."""

from collections.abc import Callable
from pathlib import Path

from rich.text import Text
from textual import on, work
from textual.app import App, ComposeResult
from textual.binding import Binding
from textual.containers import Horizontal, Vertical, VerticalScroll
from textual.screen import ModalScreen
from textual.widgets import Button, DataTable, Footer, Input, Label, OptionList, SelectionList, Static
from textual.widgets.option_list import Option
from textual.widgets.selection_list import Selection

from .audio import AudioError, Stopped
from .card import CardError
from .feeds import FeedError
from .models import Episode
from .service import Service
from .sync import Plan, SyncError
from .volumes import VolumeError, removable_volumes

EXPECTED = (AudioError, CardError, FeedError, SyncError, VolumeError)


def size_text(size: int) -> str:
    return f"{size / 1e9:.1f} GB" if size >= 1e9 else f"{size / 1e6:.0f} MB"


def duration_text(seconds: int | None) -> str:
    if not seconds:
        return ""
    hours, minutes = divmod(round(seconds / 60), 60)
    return f"{hours}h {minutes:02}m" if hours else f"{minutes}m"


def state_text(episode: Episode, wanted: bool, on_player: bool) -> str:
    if episode.error and wanted and not on_player:
        return f"! error: {episode.error}"
    if episode.skipped:
        return "- skipped"
    if episode.pinned:
        return "★ pinned, on player" if on_player else "★ pinned, queued"
    if episode.finished:
        return "✓ finished"
    if episode.in_progress:
        return "▶ in progress"
    if on_player:
        return "● on player"
    return "↓ queued" if wanted else ""


def plan_text(plan: Plan) -> str:
    summary = f"Add {len(plan.add)} ({size_text(sum(e.size for e in plan.add))}), remove {len(plan.remove)}"
    if plan.failed:
        summary += f", {len(plan.failed)} unavailable"
    lines = [f"{summary}. The player has {size_text(plan.free)} free.", ""]
    lines += [f"- {path}" for path in plan.remove]
    lines += [f"+ {e.show.title}: {e.episode.title}" for e in plan.add]
    lines += [f"! {episode.title}: {reason}" for episode, reason in plan.failed]
    return "\n".join(lines)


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
    """Choose any number of shows to import."""

    BINDINGS = [("i", "import", "Import"), ("a", "all", "All"), ("n", "none", "None"),
                ("escape", "dismiss(None)", "Cancel")]

    def __init__(self, choices: list[str]):
        super().__init__()
        self.choices = choices

    def compose(self) -> ComposeResult:
        with Vertical(classes="dialog"):
            yield Label("Import from Apple Podcasts")
            yield SelectionList(*(Selection(Text(c), n, True) for n, c in enumerate(self.choices)))
            yield Static("space: select   a: all   n: none   i: import   esc: cancel", markup=False)

    def action_import(self) -> None:
        self.dismiss(sorted(self.query_one(SelectionList).selected))

    def action_all(self) -> None:
        self.query_one(SelectionList).select_all()

    def action_none(self) -> None:
        self.query_one(SelectionList).deselect_all()


class PodsyncApp(App):
    TITLE = "podsync"
    ENABLE_COMMAND_PALETTE = False
    CSS = """
    #shows { width: 34; height: 1fr; border: round $primary; }
    #episodes { width: 1fr; height: 1fr; border: round $primary; }
    #shows:focus, #episodes:focus { border: round $accent; }
    #message, #player { height: 1; padding: 0 1; }
    #player { color: $text-muted; }
    ModalScreen { align: center middle; }
    .dialog { width: 80%; max-width: 100; height: auto; max-height: 90%; border: round $accent;
              padding: 1 2; background: $surface; }
    ConfirmScreen VerticalScroll { height: auto; max-height: 50vh; }
    .buttons { height: auto; margin-top: 1; }
    .buttons Button { margin-right: 2; }
    OptionList, SelectionList { height: auto; max-height: 16; }
    """
    BINDINGS = [
        Binding("a", "add", "Add"),
        Binding("i", "import_apple", "Import"),
        Binding("u", "unsubscribe", "Unsubscribe"),
        Binding("r", "refresh_feeds", "Refresh"),
        Binding("plus,equals_sign", "keep(1)", "Keep more", key_display="+"),
        Binding("minus", "keep(-1)", "Keep fewer", key_display="-"),
        Binding("p", "pin", "Pin"),
        Binding("x", "skip", "Skip"),
        Binding("d", "set_up", "Set up player"),
        Binding("s", "sync", "Sync"),
        Binding("q", "quit", "Quit"),
    ]

    def __init__(self, service: Service):
        super().__init__()
        self.service = service
        self.busy = False
        self.waiting = False  # a sync is ready and waiting for the player
        self.connected = False
        self.free = 0

    def compose(self) -> ComposeResult:
        with Horizontal():
            yield DataTable(id="shows", cursor_type="row")
            yield DataTable(id="episodes", cursor_type="row")
        yield Static("", id="message", markup=False)
        yield Static("", id="player", markup=False)
        yield Footer()

    def on_mount(self) -> None:
        self.shows = self.query_one("#shows", DataTable)
        self.table = self.query_one("#episodes", DataTable)
        self.shows.border_title, self.table.border_title = "Podcasts", "Episodes"
        self.shows.add_columns("Show", "Keep")
        self.table.add_columns("State", "Date", "Length", "Title")
        self.reload()
        self.say("" if self.service.library.shows() else "Press a to add your first podcast")
        self.shows.focus()
        self.check_player()
        self.set_interval(3, self.check_player)

    # Display

    def say(self, text: str) -> None:
        self.query_one("#message", Static).update(text)

    def alert(self, text: str) -> None:
        self.notify(text, severity="error", timeout=10, markup=False)

    def selected_show(self) -> str | None:
        return self._selected(self.shows)

    def selected_episode(self) -> str | None:
        return self._selected(self.table)

    @staticmethod
    def _selected(table: DataTable) -> str | None:
        if not table.row_count:
            return None
        return table.coordinate_to_cell_key(table.cursor_coordinate).row_key.value

    def reload(self) -> None:
        """Redraw everything from the library, keeping the selection."""
        rows = [(show.id, (Text(("! " if show.error else "") + show.title), str(show.keep)))
                for show in self.service.library.shows()]
        self._fill(self.shows, rows)
        self.reload_episodes()
        self.show_player()

    def reload_episodes(self) -> None:
        show = self.service.library.show(self.selected_show() or "")
        rows = []
        if show:
            episodes = self.service.library.episodes(show.id)
            present = self.service.on_player(show, episodes)
            wanted = self.service.chosen(show, episodes)
            rows = [(e.id, (Text(state_text(e, e.id in wanted, e.id in present)), e.published or "",
                            duration_text(e.duration_s), Text(e.title))) for e in episodes]
        self._fill(self.table, rows)
        self.table.border_subtitle = Text(f"Feed error: {show.error}") if show and show.error else ""

    def _fill(self, table: DataTable, rows) -> None:
        selected, old_row = self._selected(table), table.cursor_row
        with self.prevent(DataTable.RowHighlighted):
            table.clear()
            for key, cells in rows:
                table.add_row(*cells, key=key)
            keys = [key for key, _ in rows]
            if keys:
                row = keys.index(selected) if selected in keys else min(old_row, len(keys) - 1)
                table.move_cursor(row=row)

    @on(DataTable.RowHighlighted, "#shows")
    def show_changed(self) -> None:
        self.table.move_cursor(row=0)
        self.reload_episodes()

    def show_player(self) -> None:
        state = f"connected, {size_text(self.free)} free" if self.connected else "not connected"
        add, drop = self.service.pending()
        refreshed = self.service.library.get_meta("refreshed") or "never"
        self.query_one("#player", Static).update(
            f"Player: {state} · {add} to add, {drop} to remove · Feeds refreshed: {refreshed}")

    @work(thread=True, exclusive=True, group="player")
    def check_player(self) -> None:
        if self.busy:
            return
        try:
            card = self.service.player()
            free = card.free() if card else 0
        except OSError:
            card, free = None, 0
        self._from_thread(self.player_checked, card is not None, free)

    def player_checked(self, connected: bool, free: int) -> None:
        if (connected, free) != (self.connected, self.free):
            self.connected, self.free = connected, free
            self.show_player()
        if connected and self.waiting and not self.busy and not self.dialog_open():
            self.start_sync()

    # Background jobs

    def _from_thread(self, call: Callable, *args) -> None:
        try:
            self.call_from_thread(call, *args)
        except RuntimeError:
            pass  # the app is closing

    def dialog_open(self) -> bool:
        """Opening a second dialog would catch keys meant for the first."""
        return len(self.screen_stack) > 1

    def run_job(self, job: Callable, done: Callable) -> None:
        """Run job(report) in a thread, then done(result) here."""
        if self.busy:
            self.notify("Still working on the last task")
            return
        self.busy = True

        def body() -> None:
            result, error, stopped = None, None, False
            try:
                result = job(lambda text: self._from_thread(self.say, text))
            except Stopped:
                stopped = True
            except EXPECTED as caught:
                error = str(caught)
            except Exception as caught:
                error = f"Unexpected problem: {type(caught).__name__}"
                self.log.error(type(caught).__name__)
            self._from_thread(finish, result, error, stopped)

        def finish(result, error, stopped) -> None:
            self.busy = False
            self.say("")
            if error:
                self.alert(error)
            elif not stopped:
                done(result)
            self.reload()

        self.run_worker(body, thread=True, group="job")

    # Actions

    def action_add(self) -> None:
        def chosen(answer: str | Path | None) -> None:
            if isinstance(answer, Path):
                self.run_job(lambda report: self.service.import_opml(answer, report), self.imported)
            elif answer:
                self.run_job(lambda report: (report("Adding podcast..."), self.service.subscribe(answer))[1],
                             lambda show: self.say(f"Added {show.title}"))
        self.push_screen(AddScreen(self.service), chosen)

    def imported(self, result: tuple[int, list[str]]) -> None:
        added, failed = result
        self.say(f"Added {added} podcasts")
        if failed:
            self.alert("Could not add: " + ", ".join(failed))

    def action_import_apple(self) -> None:
        self.run_job(lambda report: (report("Reading Apple Podcasts..."), self.service.apple_shows())[1],
                     self.choose_apple)

    def choose_apple(self, shows) -> None:
        if self.dialog_open():
            return
        if not shows:
            self.say("Every show you follow in Apple Podcasts is already here")
            return

        def chosen(picked: list[int] | None) -> None:
            if picked:
                wanted = [shows[n] for n in picked]
                self.run_job(lambda report: self.service.subscribe_all(wanted, report), self.imported)
        self.push_screen(PickScreen([s.title for s in shows]), chosen)

    def action_unsubscribe(self) -> None:
        show = self.service.library.show(self.selected_show() or "")
        if not show:
            return

        def answered(yes: bool | None) -> None:
            if yes:
                self.service.library.unsubscribe(show.id)
                self.say(f"Unsubscribed from {show.title}")
                self.reload()
        self.push_screen(ConfirmScreen(
            f"Unsubscribe from {show.title}?\n\nAll its episodes, including pinned ones, will be removed "
            "from the player at the next sync.", "Unsubscribe"), answered)

    def action_refresh_feeds(self) -> None:
        self.run_job(self.service.refresh,
                     lambda failed: self.say(f"Refreshed. {failed} failed, marked with !" if failed else "Refreshed"))

    def action_keep(self, delta: int) -> None:
        if id := self.selected_show():
            self.service.library.change_keep(id, delta)
            self.reload()

    def action_pin(self) -> None:
        if id := self.selected_episode():
            self.service.library.toggle_pin(id)
            self.reload()

    def action_skip(self) -> None:
        if id := self.selected_episode():
            self.service.library.toggle_skip(id)
            self.reload()

    def action_set_up(self) -> None:
        if self.service.player_path:
            self.notify("Already using the folder given on the command line")
            return
        self.run_job(lambda report: (report("Looking for cards..."), removable_volumes())[1], self.choose_volume)

    def choose_volume(self, found) -> None:
        if self.dialog_open():
            return
        if not found:
            self.alert("No removable cards found. Connect the player and try again.")
            return

        def chosen(index: int | None) -> None:
            if index is not None:
                volume = found[index]
                self.run_job(lambda report: self.service.inspect(volume),
                             lambda count: self.confirm_volume(volume, count))
        self.push_screen(ChooseScreen("Which one is your player?",
                                      [f"{v.name} ({v.filesystem})" for v in found]), chosen)

    def confirm_volume(self, volume, count: int) -> None:
        if self.dialog_open():
            return
        text = f"Use {volume.name} as your player?"
        if count:
            text += (f"\n\nIt already holds {count} synced episodes. podsync will manage them, "
                     "so later syncs may remove them.")

        def answered(yes: bool | None) -> None:
            if yes:
                self.run_job(lambda report: self.service.adopt(volume.path),
                             lambda _: (self.say(f"{volume.name} is ready. Press s to sync."), self.check_player()))
        self.push_screen(ConfirmScreen(text, "Set up"), answered)

    def action_sync(self) -> None:
        if self.waiting:
            self.waiting = False
            self.say("Stopped waiting for the player")
        else:
            self.start_sync()

    def start_sync(self) -> None:
        if not self.busy:
            self.waiting = False
        self.run_job(self.service.prepare, self.prepared)

    def prepared(self, result) -> None:
        if result is None:
            self.waiting = True
            if self.service.library.devices():
                self.say("Episodes are ready. Connect the player to finish, or press s to cancel.")
            else:
                self.say("Episodes are ready. Connect the player and press d to set it up.")
            return
        if self.dialog_open():
            self.waiting = True  # the player check starts again once the dialog closes
            return
        card, plan, warning = result
        if warning:
            self.notify(warning, severity="warning", timeout=10, markup=False)
        if plan.shortfall:
            self.alert(f"The player needs {size_text(plan.shortfall)} more free space. "
                       "Keep fewer episodes or remove some pins, then sync again.")
            return

        def answered(yes: bool | None) -> None:
            if yes:
                self.run_job(lambda report: self.finish_sync(card, plan, report), self.synced)
        if plan.add or plan.remove or plan.failed:
            self.push_screen(ConfirmScreen(plan_text(plan), "Sync"), answered)
        else:
            self.call_later(answered, True)  # nothing to ask; just rewrite the episode list

    def synced(self, outcome: str | None) -> None:
        if outcome:
            self.say(outcome)
        else:
            self.notify("Something changed, so the sync is being worked out again")
            self.start_sync()

    def finish_sync(self, card, plan: Plan, report) -> str | None:
        if not self.service.apply(card, plan, report):
            return None
        report("Ejecting...")
        try:
            ejected = self.service.eject(card)
        except VolumeError:
            raise VolumeError("The episodes are copied, but the player could not be ejected. "
                              "Eject it in Finder before unplugging.") from None
        return "Synced. You can unplug the player." if ejected else "Synced."

    async def action_quit(self) -> None:
        def answered(yes: bool | None) -> None:
            if yes:
                self.service.stop.set()
                self.exit()
        if self.busy:
            self.push_screen(ConfirmScreen("Work is still in progress. Stop it and quit?\n\n"
                                           "If a sync was running, the next sync will finish it.", "Quit"), answered)
        else:
            self.exit()

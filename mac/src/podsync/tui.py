"""The terminal interface. All slow work runs in worker threads."""

import json
from collections.abc import Callable
from datetime import date
from pathlib import Path

from rich.text import Text
from textual import on, work
from textual.app import App, ComposeResult
from textual.binding import Binding
from textual.containers import Horizontal
from textual.widgets import DataTable, Footer, Input, OptionList, Static, TabbedContent, TabPane, Tabs
from textual.widgets.option_list import Option

from .audio import BYTES_PER_SECOND, AudioError, Stopped
from .banner import Banner, Step
from .books_tab import BooksPane
from .card import CardError, Headphones, PlayerStatus
from .dialogs import AddScreen, ChooseScreen, ConfirmScreen, PickScreen
from .display import duration_text, fill_table, room_text, selected_key, shorten, size_text, tick
from .feeds import FeedError
from .m4b import BookError
from .models import Episode
from .naming import BOOKS_FOLDER
from .service import Service, View
from .settings import SETTINGS
from .sync import Plan, SyncError
from .volumes import VolumeError, removable_volumes

EXPECTED = (AudioError, BookError, CardError, FeedError, SyncError, VolumeError)
TYPICAL_EPISODE_S = 45 * 60  # for feeds that do not give lengths

RESETS = {
    "pair_headphones": ("Pair new headphones", "Pair",
        "When the player next starts, it will look for new headphones. Put them in pairing mode then.\n\n"
        "Headphones it already knows stay paired."),
    "forget_headphones": ("Forget all headphones", "Forget",
        "When the player next starts, it will forget every pair of headphones and look for new ones."),
    "clear_progress": ("Clear listening history", "Clear",
        "Every episode and book will count as unplayed, here and on the player. "
        "Finished episodes may be synced again."),
    "remove_all": ("Remove everything from the player", "Remove",
        "Every episode and book podsync put on the player will be deleted. Other files are left alone.\n\n"
        "They stay ticked here, so the next sync will put them back."),
    "everything": ("Reset everything on the player", "Reset",
        "This removes all podcasts and books, restores the default settings, clears your listening history and "
        "forgets all headphones.\n\nYour subscriptions on this Mac are kept."),
}


def state_text(episode: Episode, wanted: bool, on_player: bool) -> str:
    if episode.error and wanted and not on_player:
        return f"! {episode.error}"
    parts = []
    if episode.pinned:
        parts.append("★ always keep")
    if episode.finished:
        parts.append("✓ finished")
    elif episode.in_progress:
        parts.append(f"▶ {duration_text(episode.position_s) or '0m'} in")
    if on_player:
        parts.append("on player" if wanted else "on player, to remove")
    elif wanted:
        parts.append("to add")
    return ", ".join(parts)


def date_text(published: str | None) -> str:
    """Day and month for this year, month and year for older episodes."""
    if not published:
        return ""
    day = date.fromisoformat(published)
    return day.strftime("%b %d" if day.year == date.today().year else "%b %Y")


def wanted_seconds(views: list[View]) -> int:
    return sum(e.duration_s or TYPICAL_EPISODE_S for v in views for e in v.episodes if e.id in v.wanted)


def plan_text(plan: Plan) -> str:
    size = sum(e.size for e in plan.add) + sum(e.to_copy for e in plan.add_books)
    remove = [path for path in plan.remove if path.endswith(".mp3")]  # not each book's other files
    summary = f"Add {len(plan.add) + len(plan.add_books)} ({size_text(size)}), remove {len(remove)}"
    if plan.failed:
        summary += f", {len(plan.failed)} unavailable"
    lines = [f"{summary}. The player has {size_text(plan.free)} free.", ""]
    lines += [f"- {path.removeprefix(BOOKS_FOLDER + '/')}" for path in remove]
    lines += [f"+ {e.show.title}: {e.episode.title}" for e in plan.add]
    lines += [f"+ Book: {e.book.title}" for e in plan.add_books]
    lines += [f"! {episode.title}: {reason}" for episode, reason in plan.failed]
    lines += [f"! Not this time: {book.title}: {reason}" for book, reason in plan.late_books]
    return "\n".join(lines)


class SettingsList(OptionList):
    BINDINGS = [Binding("left", "app.adjust(-1)", "Lower", key_display="←"),
                Binding("right", "app.adjust(1)", "Raise", key_display="→")]


class PodsyncApp(App):
    TITLE = "podsync"
    ENABLE_COMMAND_PALETTE = False
    HORIZONTAL_BREAKPOINTS = [(0, "-narrow"), (110, "-wide")]
    CSS = """
    Screen { overflow: hidden; }
    #tabs { height: 1fr; }
    TabPane { padding: 0; }
    DataTable { scrollbar-size-horizontal: 0; }
    BooksPane { height: 1fr; }
    #shows, #shelves { width: 40; height: 1fr; border: round $primary; }
    .-narrow #shows, .-narrow #shelves { width: 28; }
    #episodes, #books { width: 1fr; height: 1fr; border: round $primary; }
    #contents, #settings { height: 1fr; max-height: 100%; border: round $primary; }
    #shows:focus, #episodes:focus, #shelves:focus, #books:focus, #contents:focus, #settings:focus { border: round $accent; }
    #filter, #book-filter { display: none; }
    #filter.open, #book-filter.open { display: block; }
    #totals, #book-totals, #sent, #message, #player { height: 1; padding: 0 1; }
    #message { height: auto; }
    #player { color: $text-muted; }
    ModalScreen { align: center middle; }
    .dialog { width: 80%; max-width: 100; height: auto; max-height: 90%; border: round $accent;
              padding: 1 2; background: $surface; }
    ConfirmScreen VerticalScroll { height: auto; max-height: 50vh; }
    .buttons { height: auto; margin-top: 1; }
    .buttons Button { margin-right: 2; }
    .dialog OptionList, .dialog SelectionList { height: auto; max-height: 16; }
    """
    BINDINGS = [
        Binding("1", "tab('choose')", "Choose", show=False),
        Binding("2", "tab('books-tab')", "Books", show=False),
        Binding("3", "tab('on-player')", "On player", show=False),
        Binding("4", "tab('player-settings')", "Settings", show=False),
        Binding("space", "toggle", "Tick"),
        Binding("s", "sync", "Sync"),
        Binding("slash", "filter", "Filter", key_display="/"),
        Binding("escape", "clear_filter", "Clear filter", show=False),
        Binding("a", "add", "Add"),
        Binding("i", "import_apple", "Import"),
        Binding("u", "unsubscribe", "Unsubscribe"),
        Binding("r", "refresh_feeds", "Refresh"),
        Binding("plus,equals_sign", "keep(1)", "More", key_display="+"),
        Binding("minus", "keep(-1)", "Fewer", key_display="-"),
        Binding("p", "pin", "Always keep"),
        Binding("w", "send", "Send to player"),
        Binding("d", "set_up", "Set up card"),
        Binding("q", "quit", "Quit"),
    ]
    ONLY_ON = {
        "choose": {"toggle", "filter", "add", "import_apple", "unsubscribe", "refresh_feeds",
                   "keep", "pin"},
        "player-settings": {"send", "adjust", "set_up"},
    }

    def __init__(self, service: Service):
        super().__init__()
        self.service = service
        self.busy = False
        self.waiting = False  # a sync is ready and waiting for the player or for a dialog to close
        self.connected = False
        self.free = 0
        self.views: list[View] = []
        self.filters = {"shows": "", "episodes": ""}
        self.filtering = "episodes"

    def compose(self) -> ComposeResult:
        yield Banner(id="banner")
        with TabbedContent(id="tabs"):
            with TabPane("1 Choose", id="choose"):
                yield Input(id="filter", placeholder="Show titles containing...")
                with Horizontal():
                    yield DataTable(id="shows", cursor_type="row")
                    yield DataTable(id="episodes", cursor_type="row")
                yield Static("", id="totals", markup=False)
            with TabPane("2 Books", id="books-tab"):
                yield BooksPane(self.service)
            with TabPane("3 On player", id="on-player"):
                yield DataTable(id="contents", cursor_type="row")
            with TabPane("4 Player settings", id="player-settings"):
                yield SettingsList(id="settings", markup=False)
                yield Static("", id="sent", markup=False)
        yield Static("", id="message", markup=False)
        yield Static("", id="player", markup=False)
        yield Footer()

    def on_mount(self) -> None:
        self.banner = self.query_one(Banner)
        self.shows = self.query_one("#shows", DataTable)
        self.table = self.query_one("#episodes", DataTable)
        self.books = self.query_one(BooksPane)
        self.contents = self.query_one("#contents", DataTable)
        self.settings_list = self.query_one("#settings", SettingsList)
        self.query_one(Tabs).can_focus = False
        self.shows.border_title, self.table.border_title = "Podcasts", "Episodes"
        self.contents.border_title = "On the player, and what the next sync will change"
        self.settings_list.border_title = "Player settings"
        self.shows.add_columns("", "New", "Show")
        self.table.add_columns("", "Date", "Length", "State", "Title")
        self.contents.add_columns("Next sync", "Listened", "Show", "Title")
        self.reload()
        self.say("" if self.views else "Press i to import from Apple Podcasts, or a to add a podcast")
        self.shows.focus()
        self.service.converter.wake()
        self.check_player()
        self.set_interval(3, self.check_player)

    def on_unmount(self) -> None:
        self.service.close()

    # Tabs

    @property
    def tab(self) -> str:
        return self.query_one("#tabs", TabbedContent).active

    def check_action(self, action: str, parameters) -> bool:
        limited = [tab for tab, actions in self.ONLY_ON.items() if action in actions]
        return not limited or not self.is_mounted or self.tab in limited

    def action_tab(self, name: str) -> None:
        self.query_one("#tabs", TabbedContent).active = name

    @on(TabbedContent.TabActivated)
    def tab_changed(self) -> None:
        {"choose": self.shows, "books-tab": self.books.shelves, "on-player": self.contents,
         "player-settings": self.settings_list}[self.tab].focus()
        if self.tab == "on-player":
            self.contents.move_cursor(row=0)
            self.contents.call_after_refresh(self.contents.scroll_home, animate=False)
        self.refresh_bindings()

    # Display

    def say(self, text: str) -> None:
        self.query_one("#message", Static).update(text)

    def alert(self, text: str) -> None:
        self.notify(text, severity="error", timeout=10, markup=False)

    def selected_show(self) -> str | None:
        return selected_key(self.shows)

    def selected_episode(self) -> str | None:
        return selected_key(self.table)

    def reload(self) -> None:
        """Redraw everything from the library, keeping the selection."""
        self.views = self.service.views()
        self.books.shelf = self.service.bookshelf()
        self.redraw()
        self.books.redraw()

    def reload_show(self, id: str | None) -> None:
        """Redraw after a change to one show."""
        show = self.service.library.show(id or "")
        if show:
            self.views = [self.service.view(show) if v.show.id == id else v for v in self.views]
        self.redraw()

    def redraw(self) -> None:
        text = self.filters["shows"].casefold()
        fill_table(self.shows, [
            (v.show.id, (tick(v.show.enabled), str(v.show.keep), Text(("! " if v.show.error else "") + v.show.title)))
            for v in self.views if text in v.show.title.casefold()])
        self.redraw_episodes()
        self.redraw_totals()
        self.redraw_contents()
        self.redraw_settings()
        self.show_player()

    def redraw_totals(self) -> None:
        count = sum(len(v.wanted) for v in self.views)
        self.query_one("#totals", Static).update(
            f"Selected: {count} episodes · {wanted_seconds(self.views) / 3600:.0f} h{self.room()}")

    def room(self) -> str:
        return room_text(wanted_seconds(self.views) * BYTES_PER_SECOND, self.books.wanted_bytes(),
                         int(self.service.library.get_meta("capacity") or 0))

    def books_changed(self) -> None:
        """Redraw what depends on which books are wanted."""
        self.redraw_totals()
        self.redraw_contents()
        self.show_player()

    def redraw_episodes(self) -> None:
        view = next((v for v in self.views if v.show.id == self.selected_show()), None)
        rows, text = [], self.filters["episodes"].casefold()
        if view:
            rows = [(e.id, (tick(e.id in view.wanted), date_text(e.published), duration_text(e.duration_s),
                            Text(state_text(e, e.id in view.wanted, e.id in view.present)), Text(e.title)))
                    for e in view.episodes if text in e.title.casefold()]
        fill_table(self.table, rows)
        error = view.show.error if view else None
        self.table.border_subtitle = Text(f"Feed error: {error}") if error else ""

    def redraw_contents(self) -> None:
        self.items = self.service.contents(self.views)
        words = {"keep": "stays", "add": "+ add", "remove": "- remove"}
        rows = []
        for number, item in enumerate(self.items):
            e = item.item
            heard = "" if not e else "finished" if e.finished else \
                f"{duration_text(e.position_s) or '0m'} of {duration_text(e.duration_s) or '?'}" if e.in_progress else ""
            rows.append((e.id if e else f"file {number}", (words[item.change], heard, Text(shorten(item.show, 28)), Text(item.title))))
        fill_table(self.contents, rows)

    def redraw_settings(self) -> None:
        values = self.service.settings.values()
        options = [Option(Text(f"{s.label:<34}  ◂ {s.text(values[s.key])} ▸"), id=s.key) for s in SETTINGS]
        options += [None, Option(Text(f"{'Headphones':<34}  {self.headphones_text()}"), id="headphones", disabled=True)]
        options += [Option(Text(f"{label}...{self.request_text(key)}"), id=f"reset:{key}")
                    for key, (label, _, _) in RESETS.items()]
        highlighted = self.settings_list.highlighted
        self.settings_list.clear_options()
        self.settings_list.add_options(options)
        self.settings_list.highlighted = highlighted or 0
        self.query_one("#sent", Static).update(
            "The player has these settings" if self.service.settings.sent
            else "Not on the player yet. Press w to send them, or s to sync everything.")

    def status(self) -> PlayerStatus | None:
        """The player's last report, remembered from when it was connected."""
        saved = json.loads(self.service.library.get_meta("player_status") or "null")
        return PlayerStatus([Headphones(**h) for h in saved["headphones"]], saved["handled"]) if saved else None

    def headphones_text(self) -> str:
        status = self.status()
        if status is None:
            return "The player has not reported yet"
        return ", ".join(h.name + ("" if h.working else " (needs pairing again)")
                         for h in status.headphones) or "None paired"

    def request_text(self, name: str) -> str:
        asked, status = self.service.settings.requests().get(name, 0), self.status()
        done = status.handled.get(name, 0) if status else 0
        return "  (waiting for the player)" if asked > done else ""

    @on(DataTable.RowHighlighted, "#shows")
    def show_changed(self) -> None:
        self.table.move_cursor(row=0)
        self.redraw_episodes()

    def show_player(self) -> None:
        state = f"connected, {size_text(self.free)} free" if self.connected else "not connected"
        changes = [item.change for item in self.items]
        refreshed = self.service.library.get_meta("refreshed") or "never"
        self.query_one("#player", Static).update(
            f"Player: {state} · {changes.count('add')} to add, {changes.count('remove')} to remove"
            f" · Feeds refreshed: {refreshed}")

    @work(thread=True, exclusive=True, group="player")
    def check_player(self) -> None:
        if self.busy:
            return
        try:
            connected, free, changed = self.service.check_player()
        except (OSError, CardError):
            connected, free, changed = False, 0, False
        self._from_thread(self.player_checked, connected, free, changed)

    def player_checked(self, connected: bool, free: int, changed: bool) -> None:
        if changed:
            self.redraw_settings()
        if (connected, free) != (self.connected, self.free):
            self.connected, self.free = connected, free
            self.redraw_totals()
            self.books.redraw_totals()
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

    def run_job(self, job: Callable, done: Callable, title: str = "WORKING", syncing: bool = False) -> None:
        """Run job(report) in a thread, then done(result) here."""
        if self.busy:
            self.notify("Still working on the last task")
            return
        self.busy = True
        self.say("")
        self.banner.work(title, "Do not unplug the player" if syncing and self.connected else "", quiet=not syncing)

        def body() -> None:
            result, error, stopped = None, None, False
            try:
                result = job(lambda text: self._from_thread(self.banner.report, text))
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
            self.banner.clear()
            if error:
                self.alert(error)
                if syncing:
                    self.banner.show("failed", "✗ THE SYNC DID NOT FINISH", error, "Press s to try again, or Esc to hide this")
                    self.bell()
            elif not stopped:
                done(result)
            self.reload()

        self.run_worker(body, thread=True, group="job")

    # Choosing

    def action_toggle(self) -> None:
        if self.focused is self.shows and (id := self.selected_show()):
            self.service.library.toggle_show(id)
            self.reload_show(id)
        elif self.focused is self.table and (id := self.selected_episode()):
            show = self.service.library.show(self.selected_show() or "")
            if show and not show.enabled:
                self.notify("This show is turned off. Tick the show first.")
                return
            self.service.toggle_episode(id)
            self.reload_show(self.selected_show())

    def action_keep(self, delta: int) -> None:
        if id := self.selected_show():
            self.service.library.change_keep(id, delta)
            self.reload_show(id)

    def action_pin(self) -> None:
        if id := self.selected_episode():
            self.service.library.toggle_pin(id)
            self.reload_show(self.selected_show())

    def action_filter(self) -> None:
        self.filtering = "shows" if self.focused is self.shows else "episodes"
        box = self.query_one("#filter", Input)
        box.add_class("open")
        box.placeholder = f"Show only {'podcasts' if self.filtering == 'shows' else 'episodes'} containing..."
        box.value = self.filters[self.filtering]
        box.focus()

    @on(Input.Changed, "#filter")
    def filter_changed(self, event: Input.Changed) -> None:
        if self.filters[self.filtering] != event.value:
            self.filters[self.filtering] = event.value
            self.redraw()

    @on(Input.Submitted, "#filter")
    def filter_done(self) -> None:
        self.query_one("#filter", Input).set_class(bool(self.filters[self.filtering]), "open")
        (self.shows if self.filtering == "shows" else self.table).focus()

    def action_clear_filter(self) -> None:
        if self.banner.state in ("done", "failed"):
            self.banner.clear()
            return
        if self.query_one("#filter", Input).has_class("open"):
            self.filters = {"shows": "", "episodes": ""}
            self.filter_done()
            self.redraw()

    # Subscriptions

    def action_add(self) -> None:
        def chosen(answer: str | Path | None) -> None:
            if isinstance(answer, Path):
                self.run_job(lambda report: self.service.import_opml(answer, report), self.imported,
                             "ADDING PODCASTS")
            elif answer:
                self.run_job(lambda report: (report("Adding podcast..."), self.service.subscribe(answer))[1],
                             lambda show: self.say(f"Added {show.title}"), "ADDING A PODCAST")
        self.push_screen(AddScreen(self.service), chosen)

    def imported(self, result: tuple[int, list[str]]) -> None:
        added, failed = result
        self.say(f"Added {added} podcasts")
        if failed:
            self.alert("Could not add: " + ", ".join(failed))

    def action_import_apple(self) -> None:
        self.run_job(lambda report: (report("Reading Apple Podcasts..."), self.service.apple_shows())[1],
                     self.choose_apple, "READING APPLE PODCASTS")

    def choose_apple(self, shows) -> None:
        if self.dialog_open():
            return
        if not shows:
            self.say("Every show you follow in Apple Podcasts is already here")
            return

        def chosen(picked: list[int] | None) -> None:
            if picked:
                wanted = [shows[n] for n in picked]
                self.run_job(lambda report: self.service.subscribe_all(wanted, report), self.imported,
                             "ADDING PODCASTS")
        self.push_screen(PickScreen("Import from Apple Podcasts", [s.title for s in shows]), chosen)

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
                     lambda failed: self.say(f"Refreshed. {failed} failed, marked with !" if failed else "Refreshed"),
                     "REFRESHING PODCASTS")

    # Player settings

    def action_adjust(self, step: int) -> None:
        option = self.settings_list.highlighted_option
        if option and option.id in {s.key for s in SETTINGS}:
            self.service.settings.change(option.id, step)
            self.redraw_settings()

    @on(OptionList.OptionSelected, "#settings")
    def setting_selected(self, event: OptionList.OptionSelected) -> None:
        kind, _, name = (event.option_id or "").partition(":")
        if kind != "reset":
            self.notify("Use the left and right arrows to change this")
            return
        label, button, explanation = RESETS[name]

        def answered(yes: bool | None) -> None:
            if yes:
                self.run_job(lambda report: self.reset(name, report), self.say, "CHANGING THE PLAYER")
        self.push_screen(ConfirmScreen(f"{label}?\n\n{explanation}", button), answered)

    def reset(self, name: str, report) -> str:
        if name in ("remove_all", "everything"):
            card = self.service.connected_player()
            if name == "remove_all":
                count = self.service.remove_all(card, report)
                return f"Removed {count} episodes and books from the player"
            self.service.reset_player(card, report)
            return self.eject(card, report, "The player will finish resetting when it next starts.")
        if name == "clear_progress":
            self.service.clear_progress()
        else:
            self.service.settings.request(name)
        return "Press w to send this to the player"

    def action_send(self) -> None:
        def job(report) -> str:
            card = self.service.connected_player()
            report("Sending settings...")
            self.service.send_settings(card)
            return self.eject(card, report, "Settings sent.")
        self.run_job(job, self.say, "SENDING SETTINGS")

    def eject(self, card, report, done: str) -> str:
        report(Step("Almost done. Do not unplug yet.", "Finishing", 0, 0))
        try:
            ejected = self.service.eject(card)
        except VolumeError:
            raise VolumeError("Everything was saved, but the player could not be ejected. "
                              "Eject it in Finder before unplugging.") from None
        return f"{done} You can unplug the player." if ejected else done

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
            text += (f"\n\nIt already holds {count} synced episodes and books. podsync will manage them, "
                     "so later syncs may remove them.")

        def answered(yes: bool | None) -> None:
            if yes:
                self.run_job(lambda report: self.service.adopt(volume.path),
                             lambda _: (self.say(f"{volume.name} is ready. Press s to sync."), self.check_player()))
        self.push_screen(ConfirmScreen(text, "Set up"), answered)

    # Sync

    def action_sync(self) -> None:
        if self.waiting:
            self.waiting = False
            self.banner.clear()
            self.say("Stopped waiting for the player")
        else:
            self.start_sync()

    def start_sync(self) -> None:
        if not self.busy:
            self.waiting = False
        self.run_job(self.service.prepare, self.prepared, "SYNCING", syncing=True)

    def prepared(self, result) -> None:
        if result is None:
            self.waiting = True
            self.banner.show("waiting", "WAITING FOR YOUR PLAYER", "Choose Connect to Mac on the player, or put its card in this Mac.",
                             "Press s to stop waiting")
            if self.service.library.devices():
                self.say("Nothing is on the player yet. Connect it to copy the episodes, or press s to cancel. "
                         "New card? Press 4, then d, to set it up.")
            else:
                self.say("Nothing is on the player yet. Connect its card, then press 4 and d to set it up.")
            return
        if self.dialog_open():
            self.waiting = True  # the player check starts again once the dialog closes
            return
        card, plan, warning = result
        if warning:
            self.notify(warning, severity="warning", timeout=10, markup=False)
        if plan.shortfall:
            text = f"The player needs {size_text(plan.shortfall)} more free space."
            self.alert(f"{text} Keep fewer episodes or books, then sync again.")
            self.banner.show("failed", "✗ NOT ENOUGH ROOM ON THE PLAYER", text,
                             "Keep fewer episodes or books, then press s again. Esc hides this.")
            return

        def answered(yes: bool | None) -> None:
            if yes:
                self.run_job(lambda report: self.finish_sync(card, plan, report),
                             lambda outcome: self.synced(outcome, plan), "SYNCING", syncing=True)
        if plan.add or plan.remove or plan.failed or plan.add_books or plan.late_books:
            self.push_screen(ConfirmScreen(plan_text(plan), "Sync"), answered)
        else:
            self.call_later(answered, True)  # nothing to ask; just rewrite the episode list

    def synced(self, outcome: str | None, plan: Plan) -> None:
        if outcome:
            self.say(outcome)
            title = "✓ SYNCED" + (" · YOU CAN UNPLUG THE PLAYER" if "unplug" in outcome else "")
            counts = [f"{len(plan.add)} episodes"] * bool(plan.add) + [f"{len(plan.add_books)} books"] * bool(plan.add_books)
            late = len(plan.late_books)
            self.banner.show("done", title, f"Copied {' and '.join(counts)}." if counts else "Everything was already up to date.",
                             f"{late} books were not ready. When they are, sync again to add them." if late
                             else "Press Esc to hide this")
            self.bell()
        else:
            self.notify("Something changed, so the sync is being worked out again")
            self.start_sync()

    def finish_sync(self, card, plan: Plan, report) -> str | None:
        if not self.service.apply(card, plan, report):
            return None
        return self.eject(card, report, "Synced.")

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

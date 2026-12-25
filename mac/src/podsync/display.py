"""Text and table helpers shared by the tabs."""

from rich.text import Text
from textual.widgets import DataTable


def size_text(size: int) -> str:
    return f"{size / 1e9:.1f} GB" if size >= 1e9 else f"{size / 1e6:.0f} MB"


def duration_text(seconds: int | None) -> str:
    if not seconds:
        return ""
    hours, minutes = divmod(round(seconds / 60), 60)
    return f"{hours}h {minutes:02}m" if hours else f"{minutes}m"


def room_text(podcasts: int, books: int, capacity: int) -> str:
    """How much of the card everything chosen would fill, given its size or 0 if that is not known."""
    if not capacity:
        return ""
    names = "podcasts and books" if books else "podcasts"
    text = f" · {names} fill {size_text(podcasts + books)} of {size_text(capacity)}"
    return text + (" · TOO MUCH FOR THE CARD" if podcasts + books > capacity else "")


def shorten(text: str, length: int) -> str:
    return text if len(text) <= length else text[:length - 1] + "…"


def tick(on: bool) -> Text:
    return Text("[x]" if on else "[ ]")


def selected_key(table: DataTable) -> str | None:
    if not table.row_count:
        return None
    return table.coordinate_to_cell_key(table.cursor_coordinate).row_key.value


def fill_table(table: DataTable, rows) -> None:
    """Show rows of (key, cells), keeping the selection and redrawing only what changed."""
    keys = [key for key, _ in rows]
    if keys and keys == [row.key.value for row in table.ordered_rows]:
        for index, (_, cells) in enumerate(rows):
            for column, (old, new) in enumerate(zip(table.get_row_at(index), cells, strict=True)):
                if old != new:
                    table.update_cell_at((index, column), new, update_width=True)
        return
    selected, old_row = selected_key(table), table.cursor_row
    with table.prevent(DataTable.RowHighlighted):
        table.clear()
        for key, cells in rows:
            table.add_row(*cells, key=key)
        if keys:
            row = keys.index(selected) if selected in keys else min(old_row, len(keys) - 1)
            table.move_cursor(row=row)

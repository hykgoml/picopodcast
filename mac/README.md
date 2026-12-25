# podsync

A terminal app that subscribes to podcasts and syncs episodes to the player.

Needs macOS, [uv](https://docs.astral.sh/uv/) and ffmpeg (`brew install ffmpeg`).

```
uv run podsync
```

To try it without a player, use a folder instead:

```
mkdir -p ~/fake-player
uv run podsync --player-path ~/fake-player
```

Press `i` to import the shows you follow in Apple Podcasts, or `a` to add a podcast,
then `s` to sync. Keys `1` to `4` switch tabs.

- **Choose:** space ticks or unticks a show or an episode; a tick means it will be on
  the player after the next sync. Each podcast's newest 3 unplayed episodes are ticked
  for you; change that number with `+` and `-`. `p` keeps an episode even after you
  finish it. `/` filters the list you are in, and Esc clears the filter.
- **Books:** `a` imports `.m4b` audiobooks from a file or a whole folder; your files stay
  where they are and are never changed. Books are grouped by series. Space ticks a book,
  or a whole series on the left. `e` corrects the details, `f` marks a book finished or
  not started, and `u` removes it from the list.
  Ticked books are converted in the background while the app is open, about 15 seconds
  for each hour of sound, and `s` copies the ones that are ready. The player cannot play
  books yet.
- **On player:** what is on the card and what the next sync will change.
- **Player settings:** left and right change a setting, Enter runs a reset or pairs
  headphones, and `w` sends changes to the player without syncing podcasts.

Run the tests with `uv run pytest`, or faster with `uv run --with pytest-xdist pytest -n 6`.

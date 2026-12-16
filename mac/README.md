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

Press `i` to import the shows you follow in Apple Podcasts, or `a` to add a podcast, then `s` to sync. Tab moves between the two lists.
Each podcast keeps its newest 3 unplayed episodes on the player; change that with
`+` and `-`. Pin (`p`) keeps an episode until you unpin it. Skip (`x`) leaves one out.

Run the tests with `uv run pytest`.

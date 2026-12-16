import argparse
import sys
from pathlib import Path

from .audio import ffmpeg_available
from .card import CardError
from .library import Library
from .service import Service, make_client
from .tui import PodsyncApp

HOME = Path.home()


def main() -> None:
    parser = argparse.ArgumentParser(prog="podsync", description="Sync podcasts to your player.")
    parser.add_argument("--player-path", type=Path, metavar="DIR",
                        help="use a folder as the player instead of a real card")
    parser.add_argument("--data-dir", type=Path, metavar="DIR",
                        help="keep subscriptions and downloads here, for trying things out")
    args = parser.parse_args()
    if not ffmpeg_available():
        sys.exit("podsync needs ffmpeg. Install it with: brew install ffmpeg")
    if args.player_path and not args.player_path.is_dir():
        sys.exit(f"There is no folder at {args.player_path}")
    if args.data_dir:
        database, cache = args.data_dir / "library.db", args.data_dir / "cache"
    else:
        database = HOME / "Library/Application Support/podcast-player/library.db"
        cache = HOME / "Library/Caches/podcast-player"
    try:
        service = Service(Library(database), make_client(), cache, args.player_path)
    except CardError as error:
        sys.exit(str(error))
    PodsyncApp(service).run()


if __name__ == "__main__":
    main()

"""Finds and ejects the player using macOS's diskutil."""

import plistlib
import subprocess
from dataclasses import dataclass
from pathlib import Path

from .card import Card, CardError

VOLUMES = Path("/Volumes")


class VolumeError(Exception):
    pass


@dataclass(frozen=True)
class Volume:
    name: str
    path: Path
    filesystem: str

    @property
    def is_fat32(self) -> bool:
        return "FAT32" in self.filesystem


def _diskutil(*args: str) -> bytes:
    try:
        return subprocess.run(["diskutil", *args], capture_output=True, check=True, timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        raise VolumeError("macOS could not complete the disk operation") from None


def _mounted(root: Path) -> list[Path]:
    try:
        return sorted(p for p in root.iterdir() if p.is_dir() and not p.is_symlink())
    except OSError:
        return []


def removable_volumes() -> list[Volume]:
    found = []
    for path in _mounted(VOLUMES):
        try:
            info = plistlib.loads(_diskutil("info", "-plist", str(path)))
        except (VolumeError, plistlib.InvalidFileException, ValueError):
            continue
        if info.get("RemovableMediaOrExternalDevice") and info.get("WritableVolume"):
            found.append(Volume(info.get("VolumeName") or path.name, path,
                                info.get("FilesystemName") or "an unknown format"))
    return found


def find_player(known: set[str], root: Path = VOLUMES) -> Card | None:
    """The first mounted card this app has been set up with."""
    for path in _mounted(root):
        card = Card(path)
        try:
            if card.device_id() in known:
                return card
        except (CardError, OSError):
            continue
    return None


def eject(path: Path) -> None:
    _diskutil("eject", str(path))

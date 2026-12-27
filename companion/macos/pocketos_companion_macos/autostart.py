"""Start at sign-in, through a launch agent in the user's own Library. Needs no administrator."""

from __future__ import annotations

import errno
import plistlib
from pathlib import Path
from typing import Any

from pocketos_companion.launch import command

BUNDLE_ID = "io.pocketos.companion"  # also in packaging/macos/companion.spec
AGENTS = Path.home() / "Library/LaunchAgents"
# An app opened from its disk image, or straight from a download, runs from a place that disappears.
TEMPORARY = ("/Volumes/", "/private/var/folders/")


def _file() -> Path:
    return AGENTS / f"{BUNDLE_ID}.plist"


def _wanted(config_dir: Path) -> list[str]:
    return command(config_dir, "gui", "--background")


def _read() -> dict[str, Any]:
    try:
        content = plistlib.loads(_file().read_bytes())
    except (OSError, ValueError, plistlib.InvalidFileException):
        return {}
    return content if isinstance(content, dict) else {}


def state(config_dir: Path) -> str:
    """ "on" or "off". macOS does not tell when the user turned it off under Login Items."""
    return "on" if _read().get("ProgramArguments") == _wanted(config_dir) else "off"


def turn(on: bool, config_dir: Path) -> None:
    """Takes effect at the next sign-in. Turning it off leaves an entry alone that belongs to another copy."""
    wanted = _wanted(config_dir)
    if on:
        if wanted[0].startswith(TEMPORARY):
            raise OSError(errno.EPERM, "move PocketOS Companion to Applications and open it from there first")
        agent = {
            "Label": BUNDLE_ID,
            "ProgramArguments": wanted,
            "RunAtLoad": True,
            "ProcessType": "Interactive",
            "AssociatedBundleIdentifiers": BUNDLE_ID,  # the name shown under Login Items
        }
        AGENTS.mkdir(parents=True, exist_ok=True)
        _file().write_bytes(plistlib.dumps(agent))
    elif _read().get("ProgramArguments") == wanted:
        _file().unlink()

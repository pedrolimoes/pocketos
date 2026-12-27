"""Checks the packaged Windows app from its hidden start to its end.

    python tests/e2e/windows_app.py [--app FOLDER] [--prompt]

Shows no window, only the tray icon, and reads this computer without changing it.
Uses its own configuration and keyring entry and removes both. `--prompt` also sends
one tiny prompt to Claude Code, which costs quota.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import keyring
import win32gui
import win32process
from packaged import ROOT, run_app


def visible_windows(pids: set[int]) -> list[str]:
    found: list[str] = []

    def look(handle: int, _: object) -> None:
        if win32gui.IsWindowVisible(handle) and win32process.GetWindowThreadProcessId(handle)[1] in pids:
            found.append(win32gui.GetWindowText(handle) or win32gui.GetClassName(handle))

    win32gui.EnumWindows(look, None)
    return found


def forget(entry: str) -> None:
    if keyring.get_password(entry, "master-key") is not None:
        keyring.delete_password(entry, "master-key")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--app", type=Path, default=ROOT / "build/windows-app/dist/PocketOS Companion")
    parser.add_argument("--prompt", action="store_true")
    args = parser.parse_args()
    window, console = args.app / "PocketOS Companion.exe", args.app / "pocketos-companion.exe"
    python = Path(sys.executable).with_name("pythonw.exe")
    run_app("windows", window, console, python, visible_windows, forget, args.prompt)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

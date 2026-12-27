"""The search path of the user's terminal.

An app opened from the Finder or at sign-in only gets the system's folders, so it
would not find `claude` or `codex`, nor the `node` that some of them need.
"""

from __future__ import annotations

import os
import subprocess
from pathlib import Path


def search_path(current: str) -> str:
    """`current` after the folders that the user's own shell adds, as other apps with a terminal do."""
    shell = os.environ.get("SHELL") or "/bin/zsh"
    lines: list[str] = []
    try:
        done = subprocess.run(
            [shell, "-ilc", "/usr/bin/printenv PATH"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, errors="replace", timeout=5, start_new_session=True, check=False,
        )  # fmt: skip
        lines = done.stdout.split("\n")
    except (OSError, subprocess.TimeoutExpired):
        pass  # a broken profile must not keep the service from starting
    # Start-up files may print something of their own before it.
    found = next((line for line in reversed(lines) if line.startswith("/")), "")
    usual = [str(Path.home() / ".local/bin"), "/opt/homebrew/bin", "/usr/local/bin"]
    folders = [*found.split(":"), *current.split(":"), *usual]
    return ":".join(dict.fromkeys(f for f in folders if f.startswith("/")))

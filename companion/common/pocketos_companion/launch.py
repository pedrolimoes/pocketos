"""How the companion starts itself again, from an installation or from source."""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path
from typing import Any

from .paths import default_config_dir

WINDOW_EXE = "PocketOS Companion.exe"  # no console; also runs the service
CONSOLE_EXE = "pocketos-companion.exe"


def command(config_dir: Path, *args: str) -> list[str]:
    """A command that opens no console window."""
    program = Path(sys.executable)
    if getattr(sys, "frozen", False):
        window = program.with_name(WINDOW_EXE)
        start = [str(window if window.exists() else program)]
    else:
        quiet = program.with_name("pythonw.exe")
        start = [str(quiet if quiet.exists() else program), "-m", "pocketos_companion"]
    if config_dir != default_config_dir():
        start += ["--config-dir", str(config_dir)]
    return [*start, *args]


def start_service(config_dir: Path) -> None:
    flags: dict[str, Any] = (
        {"creationflags": subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP}
        if sys.platform == "win32"
        else {"start_new_session": True}
    )
    subprocess.Popen(
        command(config_dir, "run"), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **flags
    )


def main(args: list[str]) -> int:
    """Entry point of the packaged programs."""
    from .cli import main as cli_main

    if sys.platform == "win32" and "gui" not in args:
        # What the packaging tool sets for this process must not reach the apps
        # and agents that the service starts.
        import ctypes

        ctypes.windll.kernel32.SetDllDirectoryW(None)
        for name in ("TCL_LIBRARY", "TK_LIBRARY"):
            os.environ.pop(name, None)
    return cli_main(args)

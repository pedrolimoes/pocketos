"""Start at sign-in, through the user's own Run key. Needs no administrator."""

from __future__ import annotations

import subprocess
import winreg
from pathlib import Path

from pocketos_companion.launch import command

NAME = "PocketOS Companion"
RUN = r"Software\Microsoft\Windows\CurrentVersion\Run"
# Where Task Manager and Windows Settings record that the user turned an entry off.
APPROVED = r"Software\Microsoft\Windows\CurrentVersion\Explorer\StartupApproved\Run"


def _read(key: str) -> object:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
            return winreg.QueryValueEx(k, NAME)[0]
    except OSError:
        return None


def _wanted(config_dir: Path) -> str:
    return subprocess.list2cmdline(command(config_dir, "gui", "--background"))


def state(config_dir: Path) -> str:
    """ "on", "off", or "blocked" when Windows was told not to start it."""
    if _read(RUN) != _wanted(config_dir):
        return "off"
    approved = _read(APPROVED)
    return "blocked" if isinstance(approved, bytes) and approved and approved[0] & 1 else "on"


def turn(on: bool, config_dir: Path) -> None:
    """Turning it off leaves an entry alone that belongs to another copy."""
    if on:
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, RUN) as k:
            winreg.SetValueEx(k, NAME, 0, winreg.REG_SZ, _wanted(config_dir))
    elif _read(RUN) == _wanted(config_dir):
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN, 0, winreg.KEY_SET_VALUE) as k:
            winreg.DeleteValue(k, NAME)

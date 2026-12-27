"""One window per user and configuration, which another process can show or close."""

from __future__ import annotations

import ctypes
import hashlib
import threading
import time
from collections.abc import Callable
from pathlib import Path

import pywintypes
import win32api
import win32con
import win32event
import winerror


def _names(config_dir: Path) -> tuple[str, str]:
    digest = hashlib.sha256(str(config_dir).lower().encode()).hexdigest()[:12]
    return f"Local\\PocketOS-{digest}-show", f"Local\\PocketOS-{digest}-quit"


def _signal(name: str) -> bool:
    try:
        event = win32event.OpenEvent(win32con.EVENT_MODIFY_STATE, False, name)
    except pywintypes.error:
        return False
    win32event.SetEvent(event)
    event.Close()
    return True


class Instance:
    """`first` is False when a window already exists; that one was asked to show itself."""

    def __init__(self, config_dir: Path, *, show: bool = True) -> None:
        shown, quit_ = _names(config_dir)
        self._events = [win32event.CreateEvent(None, False, False, shown)]
        self.first = win32api.GetLastError() != winerror.ERROR_ALREADY_EXISTS
        if self.first:
            self._events.append(win32event.CreateEvent(None, False, False, quit_))
            return
        if show:
            ctypes.windll.user32.AllowSetForegroundWindow(-1)
            win32event.SetEvent(self._events[0])
        self._events[0].Close()

    def listen(self, on_show: Callable[[], None], on_quit: Callable[[], None]) -> None:
        def wait() -> None:
            while True:
                fired = win32event.WaitForMultipleObjects(self._events, False, win32event.INFINITE)
                (on_show if fired == win32event.WAIT_OBJECT_0 else on_quit)()

        threading.Thread(target=wait, daemon=True).start()


def close_window(config_dir: Path, timeout: float = 10) -> bool:
    """Ask the window to close. True when there is none any more."""
    name = _names(config_dir)[1]
    end = time.monotonic() + timeout
    while _signal(name):
        if time.monotonic() > end:
            return False
        time.sleep(0.2)
    return True

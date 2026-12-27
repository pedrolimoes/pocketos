"""One window per user and configuration, which another process can show or close.

The window holds a lock on a file that contains its process id. The lock ends with
the process, so an id is only trusted, and only signalled, while the lock is held.
"""

from __future__ import annotations

import fcntl
import os
import signal
import time
from collections.abc import Callable
from pathlib import Path

FILE = "window.lock"


def _holder(config_dir: Path) -> int | None:
    """The process that holds the lock, or None when there is no window."""
    try:
        file = open(config_dir / FILE)
    except FileNotFoundError:
        return None
    with file:
        for _ in range(20):
            try:
                fcntl.flock(file, fcntl.LOCK_SH | fcntl.LOCK_NB)
                return None  # closing the file gives the lock back
            except BlockingIOError:
                file.seek(0)
                if (text := file.read()).isdigit():
                    return int(text)
                time.sleep(0.05)  # it has just started and not written its id yet
    return None


def _signal(config_dir: Path, number: int) -> bool:
    pid = _holder(config_dir)
    if pid is None:
        return False
    try:
        os.kill(pid, number)
    except ProcessLookupError:
        return False
    return True


class Instance:
    """`first` is False when a window already exists; that one was asked to show itself."""

    def __init__(self, config_dir: Path, *, show: bool = True) -> None:
        self._show: Callable[[], None] = lambda: None
        config_dir.mkdir(parents=True, exist_ok=True)
        self._file = open(config_dir / FILE, "a")
        self.first = self._lock()
        if self.first:
            # Before the id is known to others: these signals would end the process.
            # `close_window` repeats its request, so one that comes before `listen` is not lost.
            signal.signal(signal.SIGUSR1, lambda *_: self._show())
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            self._file.truncate(0)
            self._file.write(str(os.getpid()))
            self._file.flush()
            return
        self._file.close()
        if show:
            _signal(config_dir, signal.SIGUSR1)

    def _lock(self) -> bool:
        for _ in range(3):  # another process may be looking at the lock for a moment
            try:
                fcntl.flock(self._file, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return True
            except BlockingIOError:
                time.sleep(0.05)
        return False

    def listen(self, on_show: Callable[[], None], on_quit: Callable[[], None]) -> None:
        """Both are called in the main thread, between any two steps of it, so they must not wait for a lock."""

        def quit_once(*_: object) -> None:
            # Python gives handled signals their default action back while it shuts down, so
            # a repeated request would then kill the process. Ignored ones stay ignored.
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            on_quit()

        self._show = on_show
        signal.signal(signal.SIGTERM, quit_once)


def close_window(config_dir: Path, timeout: float = 10) -> bool:
    """Ask the window to close. True when there is none any more."""
    end = time.monotonic() + timeout
    while _signal(config_dir, signal.SIGTERM):
        if time.monotonic() > end:
            return False
        time.sleep(0.2)
    return True

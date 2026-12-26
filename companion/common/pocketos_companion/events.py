"""A numbered, bounded event log that any number of connections can read from.

Readers keep only a position, so a slow device costs no memory: it either
catches up from the ring or skips what has already fallen out of it.
"""

from __future__ import annotations

import asyncio
import time
from collections import deque
from collections.abc import Callable
from typing import Any

from .text import StreamCleaner, cut_json

MAX_EVENTS = 500
TEXT_INTERVAL = 0.1
MAX_TEXT = 3000


class EventLog:
    def __init__(self, max_events: int = MAX_EVENTS) -> None:
        self._events: deque[dict[str, Any]] = deque(maxlen=max_events)
        self.last_n = 0
        self.wakers: set[Callable[[], None]] = set()
        self._cleaner = StreamCleaner()
        self._text = ""
        self._flushed_at = 0.0
        self._timer: asyncio.TimerHandle | None = None

    def emit(self, kind: str, **fields: Any) -> dict[str, Any]:
        """Append an event; text still waiting to be coalesced goes first."""
        self.flush()
        return self._append(kind, fields)

    def _append(self, kind: str, fields: dict[str, Any]) -> dict[str, Any]:
        self.last_n += 1
        event = {"n": self.last_n, "ts": int(time.time()), "kind": kind, **fields}
        self._events.append(event)
        for wake in list(self.wakers):
            wake()
        return event

    def add_text(self, piece: str) -> None:
        self._text += self._cleaner.feed(piece)
        if not self._text:
            return
        wait = self._flushed_at + TEXT_INTERVAL - time.monotonic()
        if wait <= 0:
            self.flush()
        elif self._timer is None:
            self._timer = asyncio.get_running_loop().call_later(wait, self.flush)

    def flush(self) -> None:
        if self._timer is not None:
            self._timer.cancel()
            self._timer = None
        text, self._text = self._text, ""
        while text:
            cut = cut_json(text, MAX_TEXT)
            self._append("text", {"text": text[:cut]})
            text = text[cut:]
        self._flushed_at = time.monotonic()

    def next_from(self, n: int) -> dict[str, Any] | None:
        """The first event whose number is at least `n`."""
        if not self._events or n > self.last_n:
            return None
        first = self._events[0]["n"]
        return self._events[max(0, n - first)]

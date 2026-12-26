"""One poller for playback state, however many devices are subscribed."""

from __future__ import annotations

import asyncio
import logging
import time
from collections.abc import Callable
from typing import Any

from .errors import RpcError
from .platform_api import MediaState, Platform, public
from .text import one_line

log = logging.getLogger(__name__)
INTERVAL = 1.0
_JUMP = 2.0


def payload(state: MediaState) -> dict[str, Any]:
    out = public(state)
    for key in ("title", "artist", "album", "app"):
        if out[key]:
            out[key] = one_line(out[key], 160)
    return out


class MediaWatch:
    def __init__(self, platform: Platform) -> None:
        self._platform = platform
        self._listeners: set[Callable[[dict[str, Any]], None]] = set()
        self._task: asyncio.Task[None] | None = None

    def add(self, listener: Callable[[dict[str, Any]], None]) -> None:
        self._listeners.add(listener)
        if self._task is None or self._task.done():
            self._task = asyncio.create_task(self._poll())

    def remove(self, listener: Callable[[dict[str, Any]], None]) -> None:
        self._listeners.discard(listener)
        if not self._listeners and self._task is not None:
            self._task.cancel()
            self._task = None

    async def _poll(self) -> None:
        last: dict[str, Any] | None = None
        last_at = 0.0
        while True:
            try:
                now = payload(await self._platform.media_state())
            except RpcError:
                return
            except Exception:
                log.exception("reading the media state failed")
                return
            at = time.monotonic()
            if last is None or self._changed(last, now, at - last_at):
                for listener in list(self._listeners):
                    listener(now)
            last, last_at = now, at
            await asyncio.sleep(INTERVAL)

    @staticmethod
    def _changed(old: dict[str, Any], new: dict[str, Any], elapsed: float) -> bool:
        """Steady playback is not a change: the device can count seconds itself."""
        if {**old, "position": None} != {**new, "position": None}:
            return True
        if old["position"] is None or new["position"] is None:
            return old["position"] != new["position"]
        expected = old["position"] + (elapsed if old["playing"] else 0)
        return abs(new["position"] - expected) > _JUMP

    async def close(self) -> None:
        self._listeners.clear()
        if self._task is not None:
            self._task.cancel()
            await asyncio.gather(self._task, return_exceptions=True)
            self._task = None

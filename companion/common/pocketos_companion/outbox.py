"""What waits to be sent to one device, and in which order.

Nothing here grows without limit: responses push back on the reader, samples
overwrite each other, run output is read from the run's own ring, notifications
drop the oldest, and pictures are limited to a few at a time.
"""

from __future__ import annotations

import asyncio
from collections import OrderedDict, deque
from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

from .errors import RpcError
from .events import EventLog
from .wire import CHUNK, encode_chunk, encode_json

MAX_CONTROL = 64
MAX_NOTICES = 20
MAX_TRANSFERS = 2

Allowed = Callable[[str], bool]


@dataclass
class Cursor:
    """A connection's position in an event log."""

    log: EventLog
    event: str
    cap: str
    n: int
    render: Callable[[dict[str, Any]], dict[str, Any]]
    until_done: bool = False


@dataclass
class _Transfer:
    cap: str | None
    xfer: int
    data: bytes
    offset: int = 0


class Outbox:
    def __init__(self, allowed: Allowed) -> None:
        self._allowed = allowed
        self._control: deque[dict[str, Any]] = deque()
        self._latest: OrderedDict[str, tuple[str | None, dict[str, Any]]] = OrderedDict()
        self._cursors: OrderedDict[str, Cursor] = OrderedDict()
        self._notices: deque[tuple[str, dict[str, Any]]] = deque(maxlen=MAX_NOTICES)
        self._transfers: deque[_Transfer] = deque()
        self._seq = 0
        self._xfer = 0
        self._wake = asyncio.Event()
        self._room = asyncio.Event()
        self._room.set()

    def wake(self) -> None:
        self._wake.set()

    async def control(self, message: dict[str, Any]) -> None:
        """Queue a response. Waits while the device is not reading its answers."""
        while len(self._control) >= MAX_CONTROL:
            self._room.clear()
            await self._room.wait()
        self._control.append(message)
        self.wake()

    def latest(self, event: str, cap: str | None, params: dict[str, Any]) -> None:
        """Queue an event of which only the newest matters."""
        self._latest[event] = (cap, params)
        self.wake()

    def drop_latest(self, event: str) -> None:
        self._latest.pop(event, None)

    def notice(self, cap: str, params: dict[str, Any]) -> None:
        self._notices.append((cap, params))
        self.wake()

    def attach(self, key: str, cursor: Cursor) -> None:
        old = self._cursors.pop(key, None)
        if old is not None:
            old.log.wakers.discard(self.wake)
        self._cursors[key] = cursor
        cursor.log.wakers.add(self.wake)
        self.wake()

    def attached(self, key: str) -> bool:
        return key in self._cursors

    def _detach(self, key: str) -> None:
        self._cursors.pop(key).log.wakers.discard(self.wake)

    def reserve_transfer(self) -> int:
        if len(self._transfers) >= MAX_TRANSFERS:
            raise RpcError("busy", "a picture is still being sent")
        self._xfer += 1
        return self._xfer

    def transfer(self, cap: str | None, xfer: int, data: bytes) -> None:
        self._transfers.append(_Transfer(cap, xfer, data))
        self.wake()

    def close(self) -> None:
        for key in list(self._cursors):
            self._detach(key)
        self._transfers.clear()

    def _event(self, name: str, params: dict[str, Any]) -> bytes:
        # Numbered only now: an event that was dropped must not leave a gap.
        frame = encode_json({"t": "evt", "seq": self._seq + 1, "n": name, "p": params})
        self._seq += 1
        return frame

    def _next_event(self) -> bytes | None:
        while self._latest:
            name, (cap, params) = self._latest.popitem(last=False)
            if cap is None or self._allowed(cap):
                return self._event(name, params)
        for key, cursor in list(self._cursors.items()):
            if not self._allowed(cursor.cap):
                self._detach(key)
                continue
            event = cursor.log.next_from(cursor.n)
            if event is None:
                continue
            cursor.n = event["n"] + 1
            self._cursors.move_to_end(key)  # take turns between runs
            frame = self._event(cursor.event, cursor.render(event))
            if cursor.until_done and event["kind"] == "done":
                self._detach(key)
            return frame
        while self._notices:
            cap, params = self._notices.popleft()
            if self._allowed(cap):
                return self._event("notify", params)
        return None

    def _next_chunk(self) -> bytes | None:
        while self._transfers:
            t = self._transfers[0]
            if t.cap is not None and not self._allowed(t.cap):
                self._transfers.popleft()
                continue
            frame = encode_chunk(t.xfer, t.offset, t.data[t.offset : t.offset + CHUNK])
            t.offset += CHUNK
            if t.offset >= len(t.data):
                self._transfers.popleft()
            return frame
        return None

    async def next_frame(self) -> bytes:
        while True:
            if self._control:
                message = self._control.popleft()
                self._room.set()
                return encode_json(message)
            frame = self._next_event() or self._next_chunk()
            if frame is not None:
                return frame
            self._wake.clear()
            await self._wake.wait()

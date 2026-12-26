"""Pairing mode: one window of two minutes, one device at a time."""

from __future__ import annotations

import asyncio
import hmac
import time
from collections.abc import Callable
from dataclasses import dataclass, field

WINDOW = 120.0
MAX_ATTEMPTS = 5
MAX_WRONG_CODES = 3


@dataclass
class PendingPair:
    device_id: str
    name: str
    model: str
    address: str
    code: str
    # Result: None approves; otherwise the `bye` code to end with.
    decision: asyncio.Future[str | None] = field(repr=False)
    device_confirmed: bool = False
    wrong_codes: int = 0


class Pairing:
    def __init__(self, clock: Callable[[], float] = time.monotonic, window: float = WINDOW) -> None:
        self._clock, self._window = clock, window
        self._deadline = 0.0
        self._attempts = 0
        self._claimed = False
        self.pending: PendingPair | None = None

    @property
    def remaining(self) -> float:
        return max(0.0, self._deadline - self._clock())

    @property
    def is_open(self) -> bool:
        return self.remaining > 0

    def open(self) -> None:
        self._deadline = self._clock() + self._window
        self._attempts = 0

    def close(self, bye: str = "pair_closed") -> None:
        self._deadline = 0.0
        self._settle(bye)

    def _settle(self, bye: str | None) -> bool:
        if self.pending is None or self.pending.decision.done():
            return False
        self.pending.decision.set_result(bye)
        return True

    def claim(self) -> bool:
        """Start an attempt. Every attempt is one guess for a machine in the
        middle, so a window only allows a few of them."""
        if not self.is_open or self._claimed:
            return False
        self._attempts += 1
        if self._attempts > MAX_ATTEMPTS:
            self.close()
            return False
        self._claimed = True
        return True

    def release(self) -> None:
        self._claimed = False
        self.pending = None

    def approve(self, code: str) -> str | None:
        """Approve the waiting device by naming its code. Returns a problem or None."""
        if self.pending is None or self.pending.decision.done():
            return "no device is waiting to be paired"
        digits = "".join(c for c in code if c.isascii() and c.isdigit())
        if not hmac.compare_digest(digits, self.pending.code):
            self.pending.wrong_codes += 1
            if self.pending.wrong_codes >= MAX_WRONG_CODES:
                self._settle("pair_denied")
                return "the code does not match; the device was rejected"
            return "the code does not match: do not pair unless the device shows exactly your code"
        self._settle(None)
        return None

    def reject(self) -> bool:
        return self._settle("pair_denied")

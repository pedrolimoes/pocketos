"""Token buckets per device and the authentication lockout per address."""

from __future__ import annotations

import time
from collections import deque
from collections.abc import Callable

Clock = Callable[[], float]


class Bucket:
    def __init__(self, rate: float, burst: float, clock: Clock = time.monotonic) -> None:
        self.rate, self.burst, self._clock = rate, burst, clock
        self._tokens = burst
        self._at = clock()

    def take(self) -> bool:
        now = self._clock()
        self._tokens = min(self.burst, self._tokens + (now - self._at) * self.rate)
        self._at = now
        if self._tokens < 1:
            return False
        self._tokens -= 1
        return True


class DeviceLimits:
    """The limits of one device. They outlive a connection, so reconnecting resets nothing."""

    def __init__(self, clock: Clock = time.monotonic) -> None:
        self._general = Bucket(30, 60, clock)
        self._input = Bucket(120, 240, clock)
        self._prompts = Bucket(12 / 60, 12, clock)
        self._power = Bucket(6 / 60, 6, clock)

    def allow(self, method: str) -> bool:
        if method.startswith("input."):
            return self._input.take()
        if not self._general.take():
            return False
        if method in ("agent.start", "assistant.ask"):
            return self._prompts.take()
        if method == "pc.power":
            return self._power.take()
        return True


class Lockout:
    """Five failures from one address within a minute lock it out for a minute."""

    def __init__(self, limit: int = 5, window: float = 60, clock: Clock = time.monotonic) -> None:
        self._limit, self._window, self._clock = limit, window, clock
        self._failures: dict[str, deque[float]] = {}
        self._until: dict[str, float] = {}

    def locked(self, address: str) -> bool:
        until = self._until.get(address)
        if until is None:
            return False
        if self._clock() >= until:
            del self._until[address]
            return False
        return True

    def fail(self, address: str) -> bool:
        """Record a failure; True when it triggers the lockout."""
        now = self._clock()
        if len(self._failures) > 1000:
            self._failures = {a: q for a, q in self._failures.items() if q and now - q[-1] < self._window}
        recent = self._failures.setdefault(address, deque(maxlen=self._limit))
        recent.append(now)
        if len(recent) == self._limit and now - recent[0] < self._window:
            self._until[address] = now + self._window
            del self._failures[address]
            return True
        return False

    def succeed(self, address: str) -> None:
        self._failures.pop(address, None)

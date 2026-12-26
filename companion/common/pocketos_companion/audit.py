"""Audit log: JSON lines, rotated. Callers pass facts, never secrets or content."""

from __future__ import annotations

import json
import threading
import time
from collections import deque
from pathlib import Path
from typing import Any

from .private_file import restrict

MAX_BYTES = 1_000_000
KEEP = 4
_REPEAT_WINDOW = 10.0


class AuditLog:
    def __init__(self, directory: Path, *, max_bytes: int = MAX_BYTES, keep: int = KEEP) -> None:
        directory.mkdir(parents=True, exist_ok=True)
        self.path = directory / "audit.jsonl"
        self._max = max_bytes
        self._keep = keep
        self._lock = threading.Lock()
        self._recent: deque[dict[str, Any]] = deque(maxlen=500)
        self._last: dict[str, float] = {}
        if self.path.exists():
            with self.path.open("rb") as f:
                f.seek(max(0, self.path.stat().st_size - 200_000))
                for line in f.read().decode("utf-8", "replace").splitlines():
                    try:
                        self._recent.append(json.loads(line))
                    except ValueError:
                        continue
        else:
            self._create()

    def _create(self) -> None:
        self.path.touch()
        restrict(self.path)

    def _rotate(self) -> None:
        for i in range(self._keep - 1, 0, -1):
            older = self.path.with_suffix(f".jsonl.{i}")
            if older.exists():
                older.replace(self.path.with_suffix(f".jsonl.{i + 1}"))
        self.path.replace(self.path.with_suffix(".jsonl.1"))
        self._create()

    def write(self, event: str, *, throttle: str | None = None, **facts: Any) -> None:
        """Append an entry. `throttle` limits repeats of the same key, so that a
        misbehaving device cannot fill the disk."""
        now = time.time()
        with self._lock:
            if throttle is not None:
                key = f"{event}:{throttle}"
                if now - self._last.get(key, 0.0) < _REPEAT_WINDOW:
                    return
                if len(self._last) > 1000:
                    self._last.clear()
                self._last[key] = now
            entry = {"ts": round(now, 3), "event": event, **facts}
            line = json.dumps(entry, ensure_ascii=False, default=str) + "\n"
            self._recent.append(entry)
            if self.path.exists() and self.path.stat().st_size + len(line) > self._max:
                self._rotate()
            with self.path.open("a", encoding="utf-8") as f:
                f.write(line)

    def tail(self, count: int) -> list[dict[str, Any]]:
        with self._lock:
            return list(self._recent)[-count:]

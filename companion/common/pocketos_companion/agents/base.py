"""The contract between a coding agent adapter and the run that it drives."""

from __future__ import annotations

import asyncio
import json
import os
import time
from abc import ABC, abstractmethod
from collections.abc import Awaitable, Callable
from dataclasses import dataclass, field
from typing import Any, Protocol

from ..text import clip


@dataclass(frozen=True)
class Session:
    id: str
    title: str
    updated: int


@dataclass(frozen=True)
class Message:
    role: str  # "user" or "agent"
    text: str


@dataclass(frozen=True)
class AgentInfo:
    available: bool
    reason: str | None = None
    version: str | None = None


class InfoCache:
    """Asks the CLI at most once at a time, and answers with the last known state
    while asking again: starting a CLI takes a second or more."""

    def __init__(self, probe: Callable[[], Awaitable[AgentInfo]]) -> None:
        self._probe = probe
        self._value: AgentInfo | None = None
        self._until = 0.0
        self._task: asyncio.Task[None] | None = None

    async def get(self) -> AgentInfo:
        if self._task is None and time.monotonic() >= self._until:
            self._task = asyncio.create_task(self._ask())
        if self._value is None and self._task is not None:
            await asyncio.shield(self._task)
        return self._value or AgentInfo(False, "The agent could not be checked")

    async def _ask(self) -> None:
        try:
            self._value = await self._probe()
            # Someone who was told to sign in will soon try again.
            self._until = time.monotonic() + (60 if self._value.available else 5)
        finally:
            self._task = None


@dataclass
class Usage:
    available: bool
    reason: str | None = None
    windows: list[dict[str, Any]] = field(default_factory=list)


class RunHandle(Protocol):
    """What an adapter may do to the run. Nothing here is estimated: an adapter
    only reports what the agent itself said."""

    cancelled: asyncio.Event

    def text(self, piece: str) -> None: ...
    def tool(self, tool_id: str, name: str, detail: str, status: str) -> None: ...
    def set_session(self, session_id: str) -> None: ...
    def error(self, text: str) -> None: ...
    def result(
        self,
        *,
        duration_ms: int | None = None,
        tokens_in: int | None = None,
        tokens_out: int | None = None,
        cost_usd: float | None = None,
        text: str | None = None,
    ) -> None: ...
    async def approve(self, title: str, detail: str) -> bool: ...


class AgentAdapter(ABC):
    id: str
    name: str
    experimental = False
    can = {"resume": True, "cancel": True, "approve": True, "usage": True}

    @abstractmethod
    async def info(self) -> AgentInfo: ...

    @abstractmethod
    async def sessions(self, path: str) -> list[Session]:
        """Newest first, at most 20, only those that belong to `path`."""

    @abstractmethod
    async def history(self, path: str, session: str) -> list[Message]:
        """Raises RpcError not_found when the session does not belong to `path`."""

    @abstractmethod
    async def run(self, run: RunHandle, path: str, prompt: str, session: str | None) -> bool:
        """Drive one prompt to its end. True when the agent finished normally.

        Must return soon after `run.cancelled` is set."""

    @abstractmethod
    async def usage(self) -> Usage: ...

    async def close(self) -> None:
        return None


def short_first(fields: dict[str, Any]) -> dict[str, Any]:
    """Long values last, so that cutting a detail cannot hide an option behind them."""
    return dict(sorted(fields.items(), key=lambda f: len(json.dumps(f[1], ensure_ascii=False)) > 200))


def show_fields(fields: dict[str, Any]) -> str:
    """`name: value` lines for an approval. Nothing is left out, not even `false`."""

    def show(value: Any) -> str:
        # A line break in a value must not be able to imitate another line.
        plain = isinstance(value, str) and "\n" not in value and "\r" not in value
        return value if plain else json.dumps(value, ensure_ascii=False)

    return "\n".join(f"{k}: {show(v)}" for k, v in short_first(fields).items())


def clip_history(messages: list[Message], budget: int = 13000) -> list[dict[str, str]]:
    """Last 20 messages, sharing one frame fairly."""
    last = messages[-20:]
    if not last:
        return []
    share = budget // len(last) - 40
    return [{"role": m.role, "text": clip(m.text, share)} for m in last]


def shown_path(path: str, root: str) -> str:
    """Relative to the project when inside it, otherwise unchanged."""
    if not os.path.isabs(path):
        return path
    try:
        relative = os.path.relpath(path, root)
    except ValueError:  # another drive
        return path
    outside = relative == os.pardir or relative.startswith(os.pardir + os.sep)
    return path if outside else relative.replace(os.sep, "/")


async def run_cli(*command: str, timeout: float = 15) -> tuple[int, str]:
    """Run a status command of an agent's CLI and return its exit code and stdout."""
    import subprocess
    import sys

    flags = {"creationflags": subprocess.CREATE_NO_WINDOW} if sys.platform == "win32" else {}
    process = await asyncio.create_subprocess_exec(
        *command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, **flags
    )
    try:
        out, _ = await asyncio.wait_for(process.communicate(), timeout)
    except TimeoutError:
        process.kill()
        await process.wait()
        return -1, ""
    return process.returncode or 0, out.decode("utf-8", "replace")

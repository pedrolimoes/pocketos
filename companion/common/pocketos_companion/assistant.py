"""The assistant: a plain conversation, with no tools and no access to files."""

from __future__ import annotations

import asyncio
import logging
import secrets
from abc import ABC, abstractmethod
from collections import OrderedDict
from pathlib import Path
from typing import Any

from claude_agent_sdk import ClaudeAgentOptions

from .agents.claude import ClaudeAdapter
from .agents.codex import CodexAdapter
from .audit import AuditLog
from .config import ConfigStore
from .errors import RpcError
from .events import EventLog
from .text import clip, visible

log = logging.getLogger(__name__)
MAX_CHATS = 20
MAX_ACTIVE = 2


class Exchange:
    """One question and its answer. Implements the parts of `RunHandle` a chat needs."""

    def __init__(self, device: str, chat: str) -> None:
        self.id = "q" + secrets.token_hex(6)
        self.device, self.chat = device, chat
        self.log = EventLog()
        self.cancelled = asyncio.Event()
        self.session: str | None = None
        self.task: asyncio.Task[None] | None = None
        self.failed = False

    def text(self, piece: str) -> None:
        self.log.add_text(piece)

    def tool(self, tool_id: str, name: str, detail: str, status: str) -> None:
        return None

    def set_session(self, session_id: str) -> None:
        self.session = session_id

    def error(self, text: str) -> None:
        if not self.failed:
            self.failed = True
            self.log.emit("error", text=clip(visible(text), 1000))

    def result(self, **_: Any) -> None:
        return None

    async def approve(self, title: str, detail: str) -> bool:
        return False

    def render(self, event: dict[str, Any]) -> dict[str, Any]:
        return {"run": self.id, "n": event["n"], "kind": event["kind"], "text": event.get("text", "")}


class Backend(ABC):
    id: str
    name: str

    @abstractmethod
    async def status(self) -> tuple[bool, str | None, list[str]]: ...

    @abstractmethod
    async def ask(self, exchange: Exchange, text: str, session: str | None, model: str | None) -> bool: ...


class ClaudeBackend(Backend):
    id, name = "claude", "Claude"
    MODELS = ["default", "sonnet", "opus", "haiku"]

    def __init__(self, adapter: ClaudeAdapter, folder: Path) -> None:
        self._adapter, self._folder = adapter, folder

    async def status(self) -> tuple[bool, str | None, list[str]]:
        info = await self._adapter.info()
        return info.available, info.reason, self.MODELS

    def options(self, session: str | None, model: str | None) -> ClaudeAgentOptions:
        return ClaudeAgentOptions(
            cwd=str(self._folder),
            cli_path=self._adapter._cli,
            system_prompt="You are the assistant on PocketOS, a pocket device with a tiny screen. "
            "Answer directly in short plain text without tables or headings. You have no tools.",
            tools=[],
            strict_mcp_config=True,
            setting_sources=[],
            permission_mode="default",
            # The question is only a question: no @file expansion, no slash commands.
            verbatim_prompts=True,
            include_partial_messages=True,
            model=None if model in (None, "default") else model,
            resume=session,
        )

    async def ask(self, exchange: Exchange, text: str, session: str | None, model: str | None) -> bool:
        client = self._adapter._factory(self.options(session, model))
        return await self._adapter._converse(client, exchange, text)


class CodexBackend(Backend):
    id, name = "codex", "Codex (experimental)"

    def __init__(self, adapter: CodexAdapter, folder: Path) -> None:
        self._adapter, self._folder = adapter, folder

    async def status(self) -> tuple[bool, str | None, list[str]]:
        info = await self._adapter.info()
        return info.available, info.reason, await self._adapter.models() if info.available else []

    async def ask(self, exchange: Exchange, text: str, session: str | None, model: str | None) -> bool:
        return await self._adapter.ask(exchange, str(self._folder), text, session, model)


class Assistant:
    def __init__(self, config: ConfigStore, audit: AuditLog, backends: list[Backend], folder: Path) -> None:
        folder.mkdir(parents=True, exist_ok=True)
        self._config, self._audit = config, audit
        self._backends = {b.id: b for b in backends}
        # (device, chat, backend) -> session of that backend
        self._chats: OrderedDict[tuple[str, str, str], str] = OrderedDict()
        self._active: dict[str, Exchange] = {}

    def _enabled(self, backend: str) -> bool:
        return self._config.current.agents.get(backend, True)

    async def _status(self, backend: Backend) -> tuple[bool, str | None, list[str]]:
        if not self._enabled(backend.id):
            return False, "turned off on the computer", []
        try:
            return await backend.status()
        except RpcError as e:
            return False, e.msg, []

    async def models(self) -> list[dict[str, Any]]:
        found = await asyncio.gather(*(self._status(b) for b in self._backends.values()))
        return [
            {"id": b.id, "name": b.name, "available": ok, "reason": reason, "models": models if ok else []}
            for b, (ok, reason, models) in zip(self._backends.values(), found, strict=True)
        ]

    async def ask(self, device: str, chat: str, text: str, backend: str | None, model: str | None) -> Exchange:
        chosen: Backend | None = None
        reason: str | None = "no assistant is available"
        if backend is not None and backend not in self._backends:
            raise RpcError("not_found", "unknown backend")
        for b in self._backends.values():
            if backend in (None, b.id):
                ok, why, models = await self._status(b)
                if ok:
                    if model is not None and model not in models:
                        raise RpcError("not_found", "unknown model")
                    chosen = b
                    break
                reason = why or reason
        if chosen is None:
            raise RpcError("unavailable", reason or "no assistant is available")
        if len(self._active) >= MAX_ACTIVE:
            raise RpcError("busy", "the assistant is still answering")
        exchange = Exchange(device, chat)
        self._active[exchange.id] = exchange
        self._audit.write("assistant.ask", device=device, backend=chosen.id, prompt_chars=len(text))
        exchange.task = asyncio.create_task(self._drive(exchange, chosen, text, model))
        return exchange

    async def _drive(self, exchange: Exchange, backend: Backend, text: str, model: str | None) -> None:
        key = (exchange.device, exchange.chat, backend.id)
        try:
            ok = await backend.ask(exchange, text, self._chats.get(key), model)
            if ok and exchange.session:
                self._chats[key] = exchange.session
                self._chats.move_to_end(key)
                while len(self._chats) > MAX_CHATS:
                    self._chats.popitem(last=False)
            elif not ok and not exchange.cancelled.is_set():
                exchange.error("the assistant could not answer")
        except RpcError as e:
            self._chats.pop(key, None)
            exchange.error(e.msg)
        except Exception as e:
            log.exception("assistant failed")
            self._chats.pop(key, None)
            exchange.error(f"the assistant stopped unexpectedly ({type(e).__name__})")
        finally:
            exchange.log.emit("done")
            self._active.pop(exchange.id, None)

    def cancel(self, device: str, run: str) -> None:
        exchange = self._active.get(run)
        if exchange is None or exchange.device != device:
            raise RpcError("not_found", "nothing to cancel")
        exchange.cancelled.set()

    def drop_device(self, device: str) -> None:
        """Nobody can read these answers any more, so stop paying for them."""
        for exchange in list(self._active.values()):
            if exchange.device == device:
                exchange.cancelled.set()

    def reset(self, device: str, chat: str) -> None:
        for key in [k for k in self._chats if k[:2] == (device, chat)]:
            del self._chats[key]

    async def close(self) -> None:
        tasks = [e.task for e in self._active.values() if e.task]
        for exchange in list(self._active.values()):
            exchange.cancelled.set()
        if tasks:
            _, pending = await asyncio.wait(tasks, timeout=5)
            for task in pending:
                task.cancel()

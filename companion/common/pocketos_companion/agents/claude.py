"""Claude Code through the Claude Agent SDK."""

from __future__ import annotations

import asyncio
import json
import logging
import shutil
import uuid
from collections.abc import AsyncIterator, Callable
from pathlib import Path
from typing import Any, Protocol

from claude_agent_sdk import (
    AssistantMessage,
    ClaudeAgentOptions,
    ClaudeSDKClient,
    ClaudeSDKError,
    PermissionResultAllow,
    PermissionResultDeny,
    RateLimitEvent,
    ResultMessage,
    StreamEvent,
    SystemMessage,
    TextBlock,
    ToolPermissionContext,
    ToolResultBlock,
    ToolUseBlock,
    UserMessage,
    get_session_info,
    get_session_messages,
    list_sessions,
)

from ..errors import RpcError
from ..text import clean, one_line
from .base import AgentAdapter, AgentInfo, InfoCache, Message, RunHandle, Session, Usage, run_cli, short_first, show_fields, shown_path

log = logging.getLogger(__name__)

_SYNTHETIC = "<synthetic>"
_WINDOWS = {
    "five_hour": "5 h",
    "seven_day": "7 days",
    "seven_day_opus": "7 days Opus",
    "seven_day_sonnet": "7 days Sonnet",
    "overage": "Extra usage",
}
# The argument that says what a tool call is about.
_SUBJECT = ("command", "file_path", "notebook_path", "pattern", "path", "url", "query", "description", "skill")


class Client(Protocol):
    async def connect(self) -> None: ...
    async def query(self, prompt: str) -> None: ...
    def receive_response(self) -> AsyncIterator[Any]: ...
    async def interrupt(self) -> None: ...
    async def disconnect(self) -> None: ...


ClientFactory = Callable[[ClaudeAgentOptions], Client]


def find_cli() -> str | None:
    """The user's own installation. npm's `.cmd` shim cannot be used safely with
    arguments, so the SDK refuses it; look for the program it points to."""
    found = shutil.which("claude")
    if found and Path(found).suffix.lower() in (".cmd", ".bat", ".ps1"):
        native = Path(found).parent / "node_modules/@anthropic-ai/claude-code/bin/claude.exe"
        return str(native) if native.is_file() else None
    return found


def subject(tool: str, args: dict[str, Any], root: str = "") -> str:
    """One line for the activity list. Never for an approval: it leaves things out."""
    for key in _SUBJECT:
        value = args.get(key)
        if isinstance(value, str) and value:
            return shown_path(value, root) if root and key.endswith("path") else value
    return json.dumps(args, ensure_ascii=False) if args else tool


def approval_detail(tool: str, args: dict[str, Any], blocked_path: str | None = None) -> str:
    """Everything the user allows by saying yes. Short arguments come before long
    ones, so that a detail that has to be cut never hides an option."""
    rest = dict(args)
    parts: list[str] = []
    if blocked_path and blocked_path not in args.values():
        parts.append(f"Reaches: {blocked_path}")

    def take(key: str) -> str | None:
        return rest.pop(key) if isinstance(rest.get(key), str) else None

    if tool in ("Bash", "PowerShell") and (command := take("command")) is not None:
        if isinstance(rest.get("description"), str):
            del rest["description"]  # the model's own summary, not something that is allowed
        return "\n".join([*parts, show_fields(rest), command]).lstrip("\n")
    if tool in ("Edit", "Write", "NotebookEdit"):
        path = take("notebook_path" if tool == "NotebookEdit" else "file_path")
        if path is not None:
            bodies = [
                (label, text)
                for key, label in (
                    ("old_string", "Replace:"), ("new_string", "With:"),
                    ("new_source", "New source:"), ("content", "Content:"),
                )
                if (text := take(key)) is not None
            ]  # fmt: skip
            head = [path, *parts, show_fields(rest)]
            return "\n".join([h for h in head if h] + [f"{label}\n{text}" for label, text in bodies])
    return "\n".join([tool, *parts, json.dumps(short_first(args), ensure_ascii=False, indent=2)])


def message_text(message: dict[str, Any]) -> str:
    content = message.get("content")
    if isinstance(content, str):
        return clean(content).strip()
    parts = [b.get("text", "") for b in content or [] if isinstance(b, dict) and b.get("type") == "text"]
    return clean("\n\n".join(p for p in parts if p)).strip()


class ClaudeAdapter(AgentAdapter):
    id = "claude"
    name = "Claude Code"

    def __init__(self, client_factory: ClientFactory | None = None, cli: str | None = None) -> None:
        self._factory: ClientFactory = client_factory or ClaudeSDKClient
        self._cli = cli or find_cli()
        self._limits: dict[str, dict[str, Any]] = {}
        self._info = InfoCache(self._probe)

    async def info(self) -> AgentInfo:
        return await self._info.get()

    async def _probe(self) -> AgentInfo:
        if self._cli is None:
            return AgentInfo(False, "Claude Code is not installed")
        try:
            (_, version), (_, status) = await asyncio.gather(
                run_cli(self._cli, "--version"), run_cli(self._cli, "auth", "status")
            )
        except OSError:
            return AgentInfo(False, "Claude Code could not be started")
        number = version.split()[0] if version.split() else None
        try:
            signed_in = json.loads(status).get("loggedIn")
        except (ValueError, AttributeError):
            signed_in = None  # an older CLI without this command; let the run tell
        if signed_in is False:
            return AgentInfo(False, "Not signed in: run `claude auth login` on the computer", number)
        return AgentInfo(True, None, number)

    def options(self, path: str, **extra: Any) -> ClaudeAgentOptions:
        return ClaudeAgentOptions(
            cwd=path,
            cli_path=self._cli,
            system_prompt={"type": "preset", "preset": "claude_code"},
            # Explicit, so that a more permissive default mode in the user's
            # settings does not apply to prompts sent from the device. The
            # user's own allow and deny rules still do.
            permission_mode="default",
            include_partial_messages=True,
            **extra,
        )

    async def sessions(self, path: str) -> list[Session]:
        found = await asyncio.to_thread(list_sessions, path, 20, 0, False)
        return [Session(s.session_id, one_line(s.summary, 120), s.last_modified // 1000) for s in found]

    async def _check_session(self, path: str, session: str) -> None:
        try:
            uuid.UUID(session)
        except ValueError:
            raise RpcError("not_found", "unknown session") from None
        if await asyncio.to_thread(get_session_info, session, path) is None:
            raise RpcError("not_found", "unknown session")

    async def history(self, path: str, session: str) -> list[Message]:
        await self._check_session(path, session)
        raw = await asyncio.to_thread(get_session_messages, session, path)
        messages = [Message("user" if m.type == "user" else "agent", message_text(m.message)) for m in raw]
        return [m for m in messages if m.text][-20:]

    async def run(self, run: RunHandle, path: str, prompt: str, session: str | None) -> bool:
        if session:
            await self._check_session(path, session)

        async def can_use_tool(tool: str, args: dict[str, Any], ctx: ToolPermissionContext) -> Any:
            if tool == "AskUserQuestion":
                return PermissionResultDeny(
                    message="The user is on a small device that cannot show this. Ask in plain text instead."
                )
            title = ctx.title or f"{ctx.display_name or tool}"
            if await run.approve(title, approval_detail(tool, args, ctx.blocked_path)):
                return PermissionResultAllow()
            return PermissionResultDeny(message="The user denied this request.")

        client = self._factory(self.options(path, resume=session, can_use_tool=can_use_tool))
        return await self._converse(client, run, prompt, path)

    async def _converse(self, client: Client, run: RunHandle, prompt: str, path: str = "") -> bool:
        interrupter: asyncio.Task[None] | None = None

        async def interrupt_when_cancelled() -> None:
            await run.cancelled.wait()
            await client.interrupt()

        try:
            await client.connect()
            if run.cancelled.is_set():
                return False
            await client.query(prompt)
            interrupter = asyncio.create_task(interrupt_when_cancelled())
            reader = _Reader(run, self._limits, path)
            # After an interrupt this keeps reading until the final result, which
            # leaves the session file in a state that can be resumed.
            async for message in client.receive_response():
                reader.feed(message)
            return reader.ok
        except ClaudeSDKError as e:
            if not run.cancelled.is_set():
                run.error(f"Claude Code failed: {one_line(str(e), 400)}")
            return False
        finally:
            if interrupter is not None:
                interrupter.cancel()
                await asyncio.gather(interrupter, return_exceptions=True)
            await client.disconnect()

    async def usage(self) -> Usage:
        if not self._limits:
            return Usage(False, "Claude has not reported its limits yet; it does so while running")
        windows = list(self._limits.values())
        if all(w["used_pct"] is None for w in windows):
            return Usage(False, "Claude only reports a percentage when a limit is near", windows)
        return Usage(True, None, windows)


class _Reader:
    """Translates SDK messages into run events."""

    def __init__(self, run: RunHandle, limits: dict[str, dict[str, Any]], root: str) -> None:
        self._run, self._limits, self._root = run, limits, root
        self._streamed = False
        self._wrote = False
        self._last = ""
        self.ok = False

    def _start_paragraph(self) -> None:
        if self._wrote:
            self._run.text("\n\n")
        self._wrote = True

    def feed(self, message: Any) -> None:
        if isinstance(message, StreamEvent):
            self._stream(message)
        elif isinstance(message, AssistantMessage):
            self._assistant(message)
        elif isinstance(message, UserMessage):
            for block in message.content if isinstance(message.content, list) else []:
                if isinstance(block, ToolResultBlock):
                    self._run.tool(block.tool_use_id, "", "", "error" if block.is_error else "ok")
        elif isinstance(message, SystemMessage):
            if message.subtype == "init" and isinstance(message.data.get("session_id"), str):
                self._run.set_session(message.data["session_id"])
        elif isinstance(message, RateLimitEvent):
            self._limit(message)
        elif isinstance(message, ResultMessage):
            self._result(message)

    def _stream(self, message: StreamEvent) -> None:
        if message.parent_tool_use_id is not None:
            return
        event = message.event
        if event.get("type") == "content_block_start" and event.get("content_block", {}).get("type") == "text":
            self._start_paragraph()
        delta = event.get("delta") or {}
        if event.get("type") == "content_block_delta" and delta.get("type") == "text_delta":
            self._streamed = True
            self._run.text(delta.get("text", ""))

    def _assistant(self, message: AssistantMessage) -> None:
        for block in message.content:
            if isinstance(block, ToolUseBlock):
                self._run.tool(block.id, block.name, subject(block.name, block.input, self._root), "running")
            elif isinstance(block, TextBlock) and message.parent_tool_use_id is None:
                self._last = block.text
                # Synthetic messages are the CLI's own errors; the result repeats them.
                if not self._streamed and message.model != _SYNTHETIC:
                    self._start_paragraph()
                    self._run.text(block.text)
        self._streamed = False

    def _limit(self, message: RateLimitEvent) -> None:
        info = message.rate_limit_info
        if info.rate_limit_type:
            used = None if info.utilization is None else round(info.utilization * 100, 1)
            self._limits[info.rate_limit_type] = {
                "label": _WINDOWS.get(info.rate_limit_type, info.rate_limit_type),
                "used_pct": used,
                "resets_at": info.resets_at,
            }

    def _result(self, message: ResultMessage) -> None:
        # `subtype` says "success" even for a failed sign-in; `is_error` does not lie.
        self.ok = not message.is_error and message.subtype == "success"
        if self._run.cancelled.is_set():
            self.ok = False
        elif not self.ok:
            reason = message.result or "; ".join(message.errors or []) or message.subtype
            self._run.error(reason)
        usage = message.usage or {}
        read = [usage.get(k) for k in ("input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens")]
        # An interrupted run reports zeros although its prompt was read: that is unknown, not free.
        tokens_in = sum(v for v in read if isinstance(v, int)) or None
        self._run.result(
            duration_ms=message.duration_ms,
            tokens_in=tokens_in,
            tokens_out=usage.get("output_tokens") if tokens_in else None,
            cost_usd=message.total_cost_usd if tokens_in else None,
            text=(message.result or self._last) if self.ok else None,
        )

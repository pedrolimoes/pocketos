"""OpenAI Codex through its app-server. Marked experimental, like the server itself."""

from __future__ import annotations

import asyncio
import json
import logging
import os
import re
import shlex
from collections.abc import Sequence
from typing import Any

from ..errors import RpcError
from ..text import clean, one_line
from .base import AgentAdapter, AgentInfo, InfoCache, Message, RunHandle, Session, Usage, run_cli, show_fields
from .codex_rpc import CodexError, CodexServer, find_cli

log = logging.getLogger(__name__)

_IDLE_EXIT = 600.0
_SOURCES = ["cli", "vscode", "exec", "appServer"]
# Item types that act on something, as opposed to talking or thinking.
_TOOLS = {"commandExecution", "fileChange", "mcpToolCall", "dynamicToolCall", "webSearch", "imageView"}
_CHAT_OFF = ("shell_tool", "apps", "plugins", "browser_use", "browser_use_external", "computer_use", "in_app_browser")


def same_path(a: str, b: str) -> bool:
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def policies(config: dict[str, Any], path: str) -> tuple[str, str | None]:
    """Approval policy and sandbox for a thread in `path`. Never `never` or
    `danger-full-access`, whatever the user's config says.

    Without a `sandbox_mode` in the config, None leaves the choice to Codex: read-only
    until the user has trusted the folder. Asking for `workspace-write` in any other
    folder makes Codex add it to the user's trusted projects for good, so do not."""
    approval = "untrusted" if config.get("approval_policy") == "untrusted" else "on-request"
    mode = config.get("sandbox_mode")
    if mode is None:
        return approval, None
    trusted = any(
        isinstance(entry, dict) and entry.get("trust_level") == "trusted" and same_path(folder, path)
        for folder, entry in (config.get("projects") or {}).items()
    )
    return approval, "workspace-write" if trusted and mode != "read-only" else "read-only"


# Fields of an approval request that do not change what is allowed: routing, a parsed
# copy of the command, and rules for the future, which are never accepted here.
_ROUTING = {
    "threadId", "turnId", "itemId", "approvalId", "startedAtMs", "reason", "commandActions",
    "availableDecisions", "proposedExecpolicyAmendment", "proposedNetworkPolicyAmendments",
}  # fmt: skip


def extras(params: dict[str, Any], handled: set[str]) -> dict[str, Any]:
    """Everything else that is set, known or not, so that it can be shown."""
    return {k: v for k, v in params.items() if k not in _ROUTING | handled and v is not None}


def show_changes(changes: list[dict[str, Any]]) -> str:
    """Every path first, then the contents, so that a cut never hides a file."""
    paths, diffs = [], []
    for change in changes:
        kind, path = change.get("kind") or {}, str(change.get("path", ""))
        moved = f" -> {kind['move_path']}" if kind.get("move_path") else ""
        paths.append(f"{kind.get('type', 'change')}: {path}{moved}")
        if change.get("diff"):
            diffs.append(f"{path}\n{change['diff']}")
    return "\n\n".join(["\n".join(paths), *diffs])


_WRAPPER = re.compile(
    r"""\s*(?P<shell>"(?:[^"\\]|\\.)*"|'[^']*'|\S+)   # program, maybe quoted
        (?:\s+[-/]\w+(?:\s+[A-Za-z]+)?)*?              # options, such as -ExecutionPolicy Bypass
        \s+(?P<flag>-command|-c|-lc|/c)\s+(?P<body>.+)""",
    re.VERBOSE | re.IGNORECASE | re.DOTALL,
)
_FLAGS = {"powershell": ("-command", "-c"), "pwsh": ("-command", "-c"), "cmd": ("/c",)} | dict.fromkeys(
    ("bash", "sh", "zsh"), ("-c", "-lc")
)


def unwrap(command: str) -> str:
    """The command inside `powershell -Command '...'` and the like. For display only:
    an approval always shows the whole command."""
    found = _WRAPPER.fullmatch(command)
    if found is None:
        return command
    program = re.split(r"[\\/]", found["shell"].strip("\"'"))[-1].lower().removesuffix(".exe")
    if found["flag"].lower() not in _FLAGS.get(program, ()):
        return command
    body = found["body"].strip()
    if body[0] in "\"'":
        try:
            words = shlex.split(body)
        except ValueError:
            return command
        if len(words) == 1:
            return words[0]
    return body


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


def describe(item: dict[str, Any], root: str) -> tuple[str, str]:
    """Name and one-line subject of a tool item."""
    kind = item.get("type")
    if kind == "commandExecution":
        return "Shell", unwrap(str(item.get("command") or ""))
    if kind == "fileChange":
        return "Edit", ", ".join(shown_path(str(c.get("path", "")), root) for c in item.get("changes") or [])
    if kind == "mcpToolCall":
        return f"{item.get('server')}.{item.get('tool')}", json.dumps(item.get("arguments"), ensure_ascii=False)
    if kind == "webSearch":
        return "Web search", str(item.get("query") or "")
    if kind == "imageView":
        return "View image", str(item.get("path") or "")
    return str(item.get("tool") or kind), ""


def succeeded(item: dict[str, Any]) -> bool:
    if item.get("type") == "commandExecution":
        return item.get("status") == "completed" and item.get("exitCode") in (0, None)
    return item.get("status", "completed") == "completed"


class _Turn:
    """An active turn: routes what the server says about one thread to one run."""

    def __init__(self, run: RunHandle, root: str, *, chat: bool) -> None:
        self.run = run
        self.root = root
        self.chat = chat
        self.finished = asyncio.Event()
        self.ok = False
        self.denied = False  # the user's "no" could only be passed on as `cancel`
        self.files: dict[str, list[dict[str, Any]]] = {}
        self.turn_id: str | None = None
        self.violated = False
        self._message: str | None = None
        self._streamed: set[str] = set()
        self._last = ""
        self._base: tuple[int, int] | None = None
        self._tokens: tuple[int, int] | None = None

    def feed(self, method: str, params: dict[str, Any]) -> None:
        if method == "item/agentMessage/delta":
            self._say(params["itemId"], params.get("delta", ""))
        elif method in ("item/started", "item/completed"):
            self._item(params["item"], method == "item/completed")
        elif method == "item/fileChange/patchUpdated":
            self.files[str(params["itemId"])] = params["changes"]
        elif method == "thread/tokenUsage/updated":
            self._count(params["tokenUsage"])
        elif method == "error" and not params.get("willRetry"):
            self.run.error(str(params.get("error", {}).get("message", "Codex reported an error")))
        elif method == "turn/completed":
            self._complete(params["turn"])
        elif method == "":
            if not self.finished.is_set():
                self.run.error("Codex stopped unexpectedly")
                self.finished.set()

    def _say(self, item_id: str, text: str) -> None:
        if item_id != self._message:
            if self._message is not None:
                self.run.text("\n\n")
            self._message = item_id
        self._streamed.add(item_id)
        self.run.text(text)

    def _item(self, item: dict[str, Any], completed: bool) -> None:
        kind, item_id = item.get("type"), str(item.get("id"))
        if kind == "agentMessage" and completed:
            self._last = item.get("text") or self._last
            if item_id not in self._streamed and item.get("text"):
                self._say(item_id, item["text"])
        elif kind in _TOOLS:
            if self.chat:
                self.violated = True  # a chat has no tools; `_play` stops the turn
                return
            name, detail = describe(item, self.root)
            if kind == "fileChange":
                self.files[item_id] = item.get("changes") or []
            if not completed:
                self.run.tool(item_id, name, detail, "running")
            else:
                self.run.tool(item_id, name, detail, "ok" if succeeded(item) else "error")

    def _count(self, usage: dict[str, Any]) -> None:
        # Totals cover the whole thread; what this run used is the difference.
        total = (usage["total"]["inputTokens"], usage["total"]["outputTokens"])
        if self._base is None:
            last = usage["last"]
            self._base = (total[0] - last["inputTokens"], total[1] - last["outputTokens"])
        self._tokens = (total[0] - self._base[0], total[1] - self._base[1])

    def _complete(self, turn: dict[str, Any]) -> None:
        self.ok = turn.get("status") == "completed"
        if turn.get("status") == "interrupted" and self.denied:
            self.run.cancelled.set()  # ended by the user's decision, which is not a failure
        if turn.get("status") == "failed":
            self.run.error(str((turn.get("error") or {}).get("message") or "Codex failed"))
        tokens = self._tokens or (None, None)
        self.run.result(
            duration_ms=turn.get("durationMs"),
            tokens_in=tokens[0],
            tokens_out=tokens[1],
            text=self._last if self.ok else None,
        )
        self.finished.set()


class CodexAdapter(AgentAdapter):
    id = "codex"
    name = "Codex"
    experimental = True

    def __init__(self, command: Sequence[str] | None = None) -> None:
        """`command` replaces the installed CLI; tests use it to run a scripted server."""
        self._custom = command is not None
        cli = find_cli()
        self._cli = cli
        self._command = list(command) if command else [cli, "app-server"] if cli else []
        self._turns: dict[str, _Turn] = {}
        self._server = CodexServer(self._command, self._notified, self._asked)
        self._info = InfoCache(self._probe)
        self._idle: asyncio.TimerHandle | None = None
        self._closing: set[asyncio.Task[None]] = set()

    async def info(self) -> AgentInfo:
        if self._custom:
            return AgentInfo(True, None, "test")
        return await self._info.get()

    async def _probe(self) -> AgentInfo:
        if self._cli is None:
            return AgentInfo(False, "Codex is not installed")
        try:
            (_, version), (status, _) = await asyncio.gather(
                run_cli(self._cli, "--version"), run_cli(self._cli, "login", "status")
            )
        except OSError:
            return AgentInfo(False, "Codex could not be started")
        number = version.split()[-1] if version.split() else None
        if status != 0:
            return AgentInfo(False, "Not signed in: run `codex login` on the computer", number)
        return AgentInfo(True, None, number)

    async def _call(self, method: str, params: dict[str, Any] | None, timeout: float = 60) -> Any:
        if not self._command:
            raise RpcError("unavailable", "Codex is not installed")
        self._keep_alive()
        try:
            return await self._server.request(method, params, timeout)
        except CodexError as e:
            raise RpcError("unavailable", one_line(str(e), 300)) from e

    def _keep_alive(self) -> None:
        """The server starts all of the user's MCP servers, so do not keep it forever."""
        if self._idle is not None:
            self._idle.cancel()
        self._idle = asyncio.get_running_loop().call_later(_IDLE_EXIT, self._stop_if_idle)

    def _stop_if_idle(self) -> None:
        if self._turns:
            self._keep_alive()
            return
        self._idle = None
        task = asyncio.create_task(self._server.close())
        self._closing.add(task)
        task.add_done_callback(self._closing.discard)

    def _notified(self, method: str, params: dict[str, Any]) -> None:
        targets = list(self._turns.values()) if method == "" else [self._turns.get(str(params.get("threadId")))]
        for turn in targets:
            if turn is not None:
                try:
                    turn.feed(method, params)
                except (KeyError, TypeError):
                    log.warning("unexpected shape of Codex notification %s", method)
                if turn.violated:
                    turn.finished.set()

    async def _asked(self, method: str, params: dict[str, Any]) -> dict[str, Any] | None:
        thread = str(params.get("threadId") or params.get("conversationId"))
        turn = self._turns.get(thread)
        if method == "item/commandExecution/requestApproval":
            return {"decision": await self._command_decision(turn, params)}
        if method == "item/fileChange/requestApproval":
            return {"decision": "accept" if await self._may_edit(turn, params) else "decline"}
        # The rest cannot be shown on the device in full, so it is refused.
        if turn is not None and method != "account/chatgptAuthTokens/refresh":
            log.info("refused Codex request %s", method)
        return {
            "item/permissions/requestApproval": {"permissions": {}, "scope": "turn"},
            "item/tool/requestUserInput": {"answers": {}},
            "item/tool/call": {"contentItems": [], "success": False},
            "mcpServer/elicitation/request": {"action": "decline", "content": None},
            "execCommandApproval": {"decision": "denied"},
            "applyPatchApproval": {"decision": "denied"},
        }.get(method)

    async def _may_edit(self, turn: _Turn | None, params: dict[str, Any]) -> bool:
        if turn is None or turn.chat:
            return False
        changes = turn.files.get(str(params.get("itemId")))
        if not changes:
            return False  # without the list of files there is nothing the user could judge
        parts = []
        if params.get("grantRoot"):
            parts.append(f"Also allows all writes for the rest of the session under: {params['grantRoot']}")
        parts += [f"Reason: {params['reason']}"] if params.get("reason") else []
        parts += [show_fields(more)] if (more := extras(params, {"grantRoot"})) else []
        return await turn.run.approve("Codex wants to edit files", "\n".join([*parts, show_changes(changes)]))

    async def _command_decision(self, turn: _Turn | None, params: dict[str, Any]) -> str:
        offered = params.get("availableDecisions")
        # `decline` lets the turn go on, but the server does not always offer it.
        refuse = "decline" if not isinstance(offered, list) or "decline" in offered else "cancel"
        command = params.get("command")
        network = params.get("networkApprovalContext")
        if turn is None or turn.chat or (isinstance(offered, list) and "accept" not in offered):
            return refuse
        kind = params.get("kind") or "command"
        if kind not in ("command", "writeStdin") or not (network or command):
            return refuse
        parts = []
        if network:
            title = "Codex wants network access"
            parts.append(show_fields(network))
        elif kind == "writeStdin":
            title = "Codex wants to type into a running program"
        else:
            title = "Codex wants to run a command"
        reason = str(params.get("reason") or "")
        if reason and not network and kind == "command" and len(reason) <= 120:
            title = one_line(reason, 120)
        elif reason:
            parts.append(f"Reason: {reason}")
        cwd = params.get("cwd")
        if cwd and not same_path(str(cwd), turn.root):
            parts.append(f"In folder: {cwd}")
        handled = {"command", "kind", "networkApprovalContext", "cwd"}
        if params.get("environmentId") == "local":
            handled.add("environmentId")
        if more := extras(params, handled):
            parts.append(show_fields(more))
        if command:
            parts.append(str(command))
        if await turn.run.approve(title, "\n".join(parts)):
            return "accept"
        turn.denied = refuse == "cancel"
        return refuse

    async def _open_thread(self, path: str, session: str | None) -> str:
        config = (await self._call("config/read", {"cwd": path}))["config"]
        approval, sandbox = policies(config, path)
        params = {"cwd": path, "approvalPolicy": approval, "approvalsReviewer": "user"}
        if sandbox:
            params["sandbox"] = sandbox
        if session:
            await self._owned_thread(path, session, False)
            opened = await self._call("thread/resume", {"threadId": session, "excludeTurns": True, **params}, 90)
        else:
            opened = await self._call("thread/start", params, 90)
        self._verify(opened)
        return opened["thread"]["id"]

    @staticmethod
    def _verify(opened: dict[str, Any]) -> None:
        """Do not take it on trust that the server applied what we asked for."""
        sandbox = (opened.get("sandbox") or {}).get("type")
        if (
            opened.get("approvalPolicy") not in ("on-request", "untrusted")
            or opened.get("approvalsReviewer") != "user"
            or sandbox not in ("workspaceWrite", "readOnly")
        ):
            raise RpcError("unavailable", "Codex did not accept the required approval settings")

    async def _owned_thread(self, path: str, session: str, turns: bool) -> dict[str, Any]:
        try:
            thread = (await self._call("thread/read", {"threadId": session, "includeTurns": turns}))["thread"]
        except RpcError as e:
            raise RpcError("not_found", "unknown session") from e
        if not same_path(str(thread.get("cwd", "")), path):
            raise RpcError("not_found", "unknown session")
        return thread

    async def sessions(self, path: str) -> list[Session]:
        params = {"cwd": path, "limit": 20, "sortKey": "updated_at", "sourceKinds": _SOURCES}
        listed = await self._call("thread/list", params)
        return [
            Session(t["id"], one_line(t.get("name") or t.get("preview") or "Untitled", 120), t["updatedAt"])
            for t in listed.get("data", [])
        ][:20]

    async def history(self, path: str, session: str) -> list[Message]:
        thread = await self._owned_thread(path, session, True)
        messages: list[Message] = []
        for turn in thread.get("turns") or []:
            for item in turn.get("items") or []:
                if item.get("type") == "userMessage":
                    text = "\n".join(c.get("text", "") for c in item.get("content") or [] if c.get("type") == "text")
                    messages.append(Message("user", clean(text)))
                elif item.get("type") == "agentMessage":
                    messages.append(Message("agent", clean(item.get("text") or "")))
        return [m for m in messages if m.text][-20:]

    async def run(self, run: RunHandle, path: str, prompt: str, session: str | None) -> bool:
        thread = await self._open_thread(path, session)
        run.set_session(thread)
        return await self._play(thread, run, path, prompt, {}, chat=False)

    async def ask(self, run: RunHandle, path: str, prompt: str, thread: str | None, model: str | None) -> bool:
        """A chat turn without tools, for the assistant."""
        if thread is None:
            opened = await self._call(
                "thread/start",
                {
                    "cwd": path,
                    "ephemeral": True,
                    "approvalPolicy": "on-request",
                    "approvalsReviewer": "user",
                    "sandbox": "read-only",
                    "model": model,
                    "developerInstructions": "Answer directly in short plain text. You have no tools here.",
                    "config": {"features": dict.fromkeys(_CHAT_OFF, False), "web_search": "disabled"},
                },
                90,
            )
            self._verify(opened)
            thread = opened["thread"]["id"]
            run.set_session(thread)
        return await self._play(thread, run, path, prompt, {"model": model} if model else {}, chat=True)

    async def _play(
        self, thread: str, run: RunHandle, path: str, prompt: str, extra: dict[str, Any], *, chat: bool
    ) -> bool:
        if thread in self._turns:
            raise RpcError("busy", "that session already has an active run")
        turn = _Turn(run, path, chat=chat)
        self._turns[thread] = turn
        try:
            if run.cancelled.is_set():
                return False
            text = [{"type": "text", "text": prompt, "text_elements": []}]
            started = await self._call("turn/start", {"threadId": thread, "input": text, **extra})
            turn_id = started["turn"]["id"]
            waits = [asyncio.create_task(turn.finished.wait()), asyncio.create_task(run.cancelled.wait())]
            try:
                await asyncio.wait(waits, return_when=asyncio.FIRST_COMPLETED)
            finally:
                for w in waits:
                    w.cancel()
            if turn.violated:
                run.error("Stopped: the assistant tried to use a tool")
            if turn.violated or not turn.finished.is_set():
                turn.finished.clear()
                await self._call("turn/interrupt", {"threadId": thread, "turnId": turn_id}, 10)
                await asyncio.wait_for(turn.finished.wait(), 10)
                return False
            return turn.ok
        except TimeoutError:
            return False
        finally:
            del self._turns[thread]
            self._keep_alive()

    async def usage(self) -> Usage:
        info = await self.info()
        if not info.available:
            return Usage(False, info.reason)
        answer = await self._call("account/rateLimits/read", None)
        limits = answer.get("rateLimits") or {}
        windows = []
        for key in ("primary", "secondary"):
            window = limits.get(key)
            if window:
                minutes = window.get("windowDurationMins")
                label = key.title() if not minutes else f"{minutes // 1440} days" if minutes >= 1440 else f"{minutes // 60} h"
                windows.append({"label": label, "used_pct": window["usedPercent"], "resets_at": window.get("resetsAt")})
        return Usage(True, None, windows) if windows else Usage(False, "Codex reported no limits for this account")

    async def models(self) -> list[str]:
        listed = await self._call("model/list", {})
        models = [m for m in listed.get("data", []) if not m.get("hidden")]
        models.sort(key=lambda m: not m.get("isDefault"))
        return [m["id"] for m in models][:12]

    async def close(self) -> None:
        if self._idle is not None:
            self._idle.cancel()
        await self._server.close()

"""Runs: prompts in progress, their event logs and their approvals.

A run belongs to the companion, not to a connection.
"""

from __future__ import annotations

import asyncio
import logging
import secrets
import time
from collections.abc import Callable
from dataclasses import dataclass
from typing import Any

from ..audit import AuditLog
from ..config import ConfigStore
from ..errors import RpcError
from ..events import EventLog
from ..text import clip, json_len, one_line, visible
from .base import AgentAdapter

log = logging.getLogger(__name__)

APPROVAL_TIMEOUT = 300.0
CANCEL_GRACE = 15.0
MAX_ACTIVE = 4
MAX_RUNS = 20
MAX_DETAIL = 6000
FINAL = ("done", "failed", "cancelled")


@dataclass
class Approval:
    req: str
    title: str
    detail: str
    expires_at: float
    answer: asyncio.Future[tuple[bool, str]]


class Run:
    """One prompt. Implements `RunHandle` for the adapter."""

    def __init__(self, agent: str, project: str, prompt: str, session: str | None, timeout: float) -> None:
        self.id = "r" + secrets.token_hex(6)
        self.agent, self.project, self.session = agent, project, session
        self.title = one_line(prompt, 80)
        self.started = int(time.time())
        self.state = ""
        self.log = EventLog()
        self.cancelled = asyncio.Event()
        self.approvals: dict[str, Approval] = {}
        self.task: asyncio.Task[None] | None = None
        self._timeout = timeout
        self._tools: dict[str, tuple[str, str]] = {}
        self.on_approval: Callable[[Run, Approval], None] = lambda run, approval: None
        self.on_decision: Callable[[Run, Approval, bool, str], None] = lambda *args: None
        self.set_state("starting")

    @property
    def active(self) -> bool:
        return self.state not in FINAL

    def set_state(self, state: str) -> None:
        if state == self.state:
            return
        self.state = state
        fields = {"session": self.session} if self.session else {}
        self.log.emit("state", state=state, **fields)

    def set_session(self, session_id: str) -> None:
        new = session_id != self.session
        self.session = session_id
        if self.state == "starting":
            self.set_state("working")
        elif new:
            self.log.emit("state", state=self.state, session=session_id)

    def text(self, piece: str) -> None:
        self.log.add_text(piece)

    def tool(self, tool_id: str, name: str, detail: str, status: str) -> None:
        tool_id = tool_id[:64]
        if status == "running":
            self._tools[tool_id] = (one_line(name, 60), one_line(detail, 300))
        elif tool_id not in self._tools:
            return
        shown_name, shown_detail = self._tools[tool_id] if status == "running" else self._tools.pop(tool_id)
        self.log.emit("tool", id=tool_id, name=shown_name, detail=shown_detail, status=status)

    def error(self, text: str) -> None:
        self.log.emit("error", text=clip(visible(text), 2000))

    def result(
        self,
        *,
        duration_ms: int | None = None,
        tokens_in: int | None = None,
        tokens_out: int | None = None,
        cost_usd: float | None = None,
        text: str | None = None,
    ) -> None:
        self.log.emit(
            "result",
            duration_ms=duration_ms,
            tokens_in=tokens_in,
            tokens_out=tokens_out,
            cost_usd=cost_usd,
            text=one_line(text, 600) if text else None,
        )

    async def approve(self, title: str, detail: str) -> bool:
        if self.cancelled.is_set():
            return False
        detail = visible(detail)
        if json_len(detail) > MAX_DETAIL:
            shown = clip(detail, MAX_DETAIL)
            # Say so first: an approval must not look complete when it is not.
            detail = f"[Cut: {len(detail) - len(shown)} more characters are not shown]\n{shown}"
        expires_at = time.time() + self._timeout
        approval = Approval(
            "a" + secrets.token_hex(4), one_line(title, 120), detail, expires_at,
            asyncio.get_running_loop().create_future(),
        )  # fmt: skip
        self.approvals[approval.req] = approval
        self.set_state("waiting")
        self.log.emit(
            "approval", req=approval.req, title=approval.title, detail=detail, expires_in=round(self._timeout)
        )
        self.on_approval(self, approval)
        try:
            allow, by = await asyncio.wait_for(approval.answer, self._timeout)
        except TimeoutError:
            allow, by = False, "timeout"
        finally:
            self.approvals.pop(approval.req, None)
        self.log.emit("approval_done", req=approval.req, decision="allow" if allow else "deny", by=by)
        self.on_decision(self, approval, allow, by)
        if not self.approvals and self.active:
            self.set_state("working")
        return allow

    def decide(self, req: str, allow: bool, by: str) -> None:
        approval = self.approvals.get(req)
        if approval is None or approval.answer.done():
            raise RpcError("not_found", "that request was already answered or has expired")
        approval.answer.set_result((allow, by))

    def request_cancel(self, by: str) -> None:
        self.cancelled.set()
        for approval in list(self.approvals.values()):
            if not approval.answer.done():
                approval.answer.set_result((False, by))

    def finish(self, state: str) -> None:
        for tool_id in list(self._tools):
            self.tool(tool_id, "", "", "error")
        self.set_state(state)

    def render(self, event: dict[str, Any]) -> dict[str, Any]:
        """The event as sent now. A replayed approval must show the time really left."""
        out = {"run": self.id, **event}
        if event["kind"] == "approval":
            pending = self.approvals.get(event["req"])
            out["expires_in"] = max(0, round(pending.expires_at - time.time())) if pending else 0
        return out

    def summary(self) -> dict[str, Any]:
        return {
            "run": self.id,
            "agent": self.agent,
            "project": self.project,
            "session": self.session,
            "title": self.title,
            "state": self.state,
            "started": self.started,
            "last_n": self.log.last_n,
        }


Notifier = Callable[[Run, str, str, str], None]


class RunManager:
    def __init__(
        self,
        config: ConfigStore,
        audit: AuditLog,
        adapters: list[AgentAdapter],
        *,
        approval_timeout: float = APPROVAL_TIMEOUT,
        cancel_grace: float = CANCEL_GRACE,
    ) -> None:
        self._config, self._audit = config, audit
        self.adapters = {a.id: a for a in adapters}
        self._timeout, self._grace = approval_timeout, cancel_grace
        self.runs: dict[str, Run] = {}
        self.notify: Notifier = lambda run, title, body, level: None

    def adapter(self, agent: str) -> AgentAdapter:
        adapter = self.adapters.get(agent)
        if adapter is None:
            raise RpcError("not_found", "unknown agent")
        if not self._config.current.agents.get(agent, True):
            raise RpcError("unavailable", f"{adapter.name} is turned off on the computer")
        return adapter

    def project_path(self, project: str) -> str:
        """Agents only ever run in a folder that is approved right now."""
        folder = self._config.project(project)
        if folder is None:
            raise RpcError("not_found", "that project is not approved")
        from pathlib import Path

        if not Path(folder.path).is_dir():
            raise RpcError("unavailable", "the project folder no longer exists")
        return folder.path

    def get(self, run_id: str) -> Run:
        run = self.runs.get(run_id)
        if run is None:
            raise RpcError("not_found", "unknown run")
        return run

    async def describe(self) -> list[dict[str, Any]]:
        async def one(adapter: AgentAdapter) -> dict[str, Any]:
            if self._config.current.agents.get(adapter.id, True):
                info = await adapter.info()
            else:
                from .base import AgentInfo

                info = AgentInfo(False, "turned off on the computer")
            return {
                "id": adapter.id,
                "name": adapter.name,
                "available": info.available,
                "reason": info.reason,
                "version": info.version,
                "experimental": adapter.experimental,
                "can": adapter.can,
            }

        return list(await asyncio.gather(*(one(a) for a in self.adapters.values())))

    async def start(self, agent: str, project: str, prompt: str, session: str | None, device: str) -> Run:
        adapter = self.adapter(agent)
        path = self.project_path(project)
        info = await adapter.info()
        if not info.available:
            raise RpcError("unavailable", info.reason or f"{adapter.name} is not available")
        # Checked after the await above, so that two quick starts cannot both pass.
        active = [r for r in self.runs.values() if r.active]
        if len(active) >= MAX_ACTIVE:
            raise RpcError("busy", f"{MAX_ACTIVE} runs are already active")
        if session and any(r.session == session for r in active):
            raise RpcError("busy", "that session already has an active run")
        run = Run(agent, project, prompt, session, self._timeout)
        run.on_approval = self._approval_requested
        run.on_decision = self._approval_decided
        self.runs[run.id] = run
        finished = [r for r in self.runs.values() if not r.active]
        for old in finished[: max(0, len(self.runs) - MAX_RUNS)]:
            del self.runs[old.id]
        self._audit.write(
            "agent.start", device=device, agent=agent, project=project, run=run.id,
            resumed=session is not None, prompt_chars=len(prompt),
        )  # fmt: skip
        run.task = asyncio.create_task(self._drive(run, adapter, path, prompt))
        return run

    async def _drive(self, run: Run, adapter: AgentAdapter, path: str, prompt: str) -> None:
        work = asyncio.create_task(adapter.run(run, path, prompt, run.session))
        watch = asyncio.create_task(run.cancelled.wait())
        ok = False
        try:
            await asyncio.wait({work, watch}, return_when=asyncio.FIRST_COMPLETED)
            if not work.done():
                # The adapter interrupts the agent itself; force it only if that hangs.
                await asyncio.wait({work}, timeout=self._grace)
                if not work.done():
                    work.cancel()
            ok = await work
        except RpcError as e:
            run.error(e.msg)
        except asyncio.CancelledError:
            if not run.cancelled.is_set():
                run.request_cancel("computer")
            if not work.done():
                work.cancel()
        except Exception as e:
            log.exception("agent run failed")
            run.error(f"{adapter.name} stopped unexpectedly ({type(e).__name__})")
        finally:
            watch.cancel()
            state = "cancelled" if run.cancelled.is_set() else "done" if ok else "failed"
            run.finish(state)
            self._audit.write("agent.end", run=run.id, agent=run.agent, state=state)
            if state != "cancelled":
                word, level = ("finished", "success") if ok else ("failed", "error")
                self.notify(run, f"{adapter.name} {word}", run.title, level)

    def _approval_requested(self, run: Run, approval: Approval) -> None:
        name = self.adapters[run.agent].name
        self._audit.write("agent.approval", run=run.id, req=approval.req, title=approval.title)
        self.notify(run, f"{name} needs your approval", approval.title, "warning")

    def _approval_decided(self, run: Run, approval: Approval, allow: bool, by: str) -> None:
        self._audit.write(
            "agent.approval_done", run=run.id, req=approval.req, decision="allow" if allow else "deny", by=by
        )

    def cancel(self, run_id: str, by: str) -> None:
        run = self.get(run_id)
        if run.active:
            self._audit.write("agent.cancel", run=run.id, by=by)
            run.request_cancel(by)

    def list(self) -> list[dict[str, Any]]:
        return [r.summary() for r in reversed(self.runs.values())]

    async def close(self) -> None:
        tasks = [r.task for r in self.runs.values() if r.task and not r.task.done()]
        for run in self.runs.values():
            if run.active:
                run.request_cancel("computer")
        if tasks:
            _, pending = await asyncio.wait(tasks, timeout=8)
            for task in pending:
                task.cancel()
            await asyncio.gather(*pending, return_exceptions=True)
        for adapter in self.adapters.values():
            await adapter.close()

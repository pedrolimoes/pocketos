"""Client for `codex app-server`: JSON-RPC without the version field, one message per line."""

from __future__ import annotations

import asyncio
import json
import logging
import shutil
import subprocess
import sys
from collections.abc import Awaitable, Callable, Sequence
from pathlib import Path
from typing import Any

from .. import __version__

log = logging.getLogger(__name__)
_MAX_LINE = 32 * 1024 * 1024

Notification = Callable[[str, dict[str, Any]], None]
ServerRequest = Callable[[str, dict[str, Any]], Awaitable[dict[str, Any] | None]]


class CodexError(Exception):
    pass


def find_cli() -> str | None:
    found = shutil.which("codex")
    if found and sys.platform == "win32" and Path(found).suffix.lower() != ".exe":
        # npm installs a script; the program itself can be started without a shell.
        packages = Path(found).parent / "node_modules/@openai"
        native = sorted(packages.glob("**/vendor/*/bin/codex.exe"))
        return str(native[0]) if native else None
    return found


class CodexServer:
    """One app-server process. `on_request` answers what the server asks us;
    None means "unknown", which is refused rather than left hanging."""

    def __init__(self, command: Sequence[str], on_notification: Notification, on_request: ServerRequest) -> None:
        self._command = list(command)
        self._on_notification, self._on_request = on_notification, on_request
        self._process: asyncio.subprocess.Process | None = None
        self._next_id = 0
        self._waiting: dict[int, asyncio.Future[Any]] = {}
        self._tasks: set[asyncio.Task[Any]] = set()
        self._start_lock = asyncio.Lock()
        self._reader: asyncio.Task[None] | None = None

    @property
    def running(self) -> bool:
        return self._process is not None and self._process.returncode is None

    async def ensure_started(self) -> None:
        async with self._start_lock:
            if self.running:
                return
            flags = {"creationflags": subprocess.CREATE_NO_WINDOW} if sys.platform == "win32" else {}
            try:
                self._process = await asyncio.create_subprocess_exec(
                    *self._command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                    limit=_MAX_LINE, **flags,
                )  # fmt: skip
            except OSError as e:
                raise CodexError("Codex could not be started") from e
            self._reader = asyncio.create_task(self._read(self._process))
            await self._request(
                "initialize", {"clientInfo": {"name": "pocketos", "title": "PocketOS", "version": __version__}}, 30
            )
            await self._send({"method": "initialized"})

    async def request(self, method: str, params: dict[str, Any] | None, timeout: float = 60) -> Any:
        await self.ensure_started()
        return await self._request(method, params, timeout)

    async def _request(self, method: str, params: dict[str, Any] | None, timeout: float) -> Any:
        self._next_id += 1
        request_id = self._next_id
        future: asyncio.Future[Any] = asyncio.get_running_loop().create_future()
        self._waiting[request_id] = future
        try:
            await self._send({"id": request_id, "method": method, "params": params})
            return await asyncio.wait_for(future, timeout)
        except TimeoutError as e:
            raise CodexError(f"Codex did not answer {method}") from e
        finally:
            self._waiting.pop(request_id, None)

    async def _send(self, message: dict[str, Any]) -> None:
        if self._process is None or self._process.stdin is None or not self.running:
            raise CodexError("Codex is not running")
        try:
            self._process.stdin.write(json.dumps(message, ensure_ascii=False).encode("utf-8", "replace") + b"\n")
            await self._process.stdin.drain()
        except (ConnectionError, RuntimeError) as e:
            raise CodexError("Codex stopped") from e

    async def _read(self, process: asyncio.subprocess.Process) -> None:
        assert process.stdout is not None
        try:
            while line := await process.stdout.readline():
                try:
                    message = json.loads(line)
                except ValueError:
                    continue
                if isinstance(message, dict):
                    self._dispatch(message)
        except (ValueError, ConnectionError):
            log.error("unreadable output from the Codex app-server")
        finally:
            if process.returncode is None:
                process.kill()
            await process.wait()
            for future in self._waiting.values():
                if not future.done():
                    future.set_exception(CodexError("Codex stopped"))
            self._on_notification("", {})  # tells active turns that the server is gone

    def _dispatch(self, message: dict[str, Any]) -> None:
        method = message.get("method")
        params = message.get("params") if isinstance(message.get("params"), dict) else {}
        if method is None:
            future = self._waiting.get(message.get("id", -1))
            if future is None or future.done():
                return
            if "error" in message:
                error = message["error"]
                text = error.get("message") if isinstance(error, dict) else str(error)
                future.set_exception(CodexError(str(text)))
            else:
                future.set_result(message.get("result"))
        elif "id" in message:
            task = asyncio.create_task(self._answer(message["id"], method, params))
            self._tasks.add(task)
            task.add_done_callback(self._tasks.discard)
        else:
            self._on_notification(method, params)

    async def _answer(self, request_id: Any, method: str, params: dict[str, Any]) -> None:
        try:
            result = await self._on_request(method, params)
        except Exception:
            log.exception("failed to answer Codex request %s", method)
            result = None
        reply: dict[str, Any] = {"id": request_id}
        if result is None:
            reply["error"] = {"code": -32601, "message": "not supported by PocketOS"}
        else:
            reply["result"] = result
        try:
            await self._send(reply)
        except CodexError:
            log.info("Codex stopped before %s was answered", method)

    async def close(self) -> None:
        process = self._process
        if process is None:
            return
        if process.returncode is None and process.stdin is not None:
            process.stdin.close()  # the server exits on end of input
            try:
                await asyncio.wait_for(process.wait(), 5)
            except TimeoutError:
                process.kill()
        if self._reader is not None:
            # An MCP server that outlives Codex would keep the pipe open.
            _, unfinished = await asyncio.wait({self._reader}, timeout=2)
            if unfinished:
                self._reader.cancel()
                await asyncio.gather(self._reader, return_exceptions=True)
        self._process = None

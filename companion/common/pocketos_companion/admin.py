"""The admin channel: loopback only, JSON lines, first line carries the token.

A web page cannot talk to it, because the first line of an HTTP request is not
the token.
"""

from __future__ import annotations

import asyncio
import hmac
import json
import logging
import os
import secrets
from collections.abc import Awaitable, Callable
from dataclasses import asdict
from pathlib import Path
from typing import Any

from .agents.runs import Run
from .capabilities import ALL, DESCRIPTIONS, ordered
from .config import App, ConfigError, new_id
from .errors import RpcError
from .images import BACKGROUND, import_background
from .network import lan
from .private_file import write_private
from .service import Service

log = logging.getLogger(__name__)
FILE = "admin.json"
_MAX_LINE = 65536


class AdminError(Exception):
    """A problem to show to the user."""


Command = Callable[[dict[str, Any]], Awaitable[Any]]


def _text(p: dict[str, Any], name: str) -> str:
    value = p.get(name)
    if not isinstance(value, str) or not value.strip():
        raise AdminError(f"{name} is required")
    return value


def _flag(p: dict[str, Any], name: str) -> bool:
    value = p.get(name)
    if not isinstance(value, bool):
        raise AdminError(f"{name} must be true or false")
    return value


class AdminServer:
    def __init__(self, service: Service) -> None:
        self._service = service
        self._token = secrets.token_hex(32)
        self._server: asyncio.Server | None = None
        self._path = service.config_dir / FILE
        self._clients: set[asyncio.StreamWriter] = set()
        self.stop_requested = asyncio.Event()
        self._commands: dict[str, Command] = {
            name.removeprefix("cmd_").replace("__", "."): getattr(self, name)
            for name in dir(self)
            if name.startswith("cmd_")
        }

    async def start(self) -> None:
        self._server = await asyncio.start_server(self._client, "127.0.0.1", 0, limit=_MAX_LINE)
        port = self._server.sockets[0].getsockname()[1]
        body = {"port": port, "token": self._token, "pid": os.getpid()}
        write_private(self._path, json.dumps(body).encode())

    async def stop(self) -> None:
        self._path.unlink(missing_ok=True)
        if self._server is not None:
            self._server.close()
            for writer in list(self._clients):
                writer.close()
            await self._server.wait_closed()

    async def _client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        self._clients.add(writer)
        try:
            async with asyncio.timeout(5):
                first = await reader.readline()
            try:
                offered = json.loads(first).get("token")
            except (ValueError, AttributeError):
                offered = None
            if not isinstance(offered, str) or not hmac.compare_digest(offered.encode(), self._token.encode()):
                self._service.audit.write("admin.refused", throttle="admin")
                return
            while line := await reader.readline():
                writer.write(json.dumps(await self._run(line), ensure_ascii=False).encode("utf-8", "replace") + b"\n")
                await writer.drain()
        except (ConnectionError, TimeoutError, ValueError):
            pass  # ValueError: a line above the limit
        finally:
            self._clients.discard(writer)
            writer.close()

    async def _run(self, line: bytes) -> dict[str, Any]:
        try:
            request = json.loads(line)
            command = self._commands.get(request.get("cmd"))
            params = request.get("p") or {}
            if command is None or not isinstance(params, dict):
                raise AdminError("unknown command")
            return {"ok": True, "r": await command(params)}
        except (AdminError, ConfigError) as e:
            return {"ok": False, "error": str(e)}
        except RpcError as e:
            return {"ok": False, "error": e.msg}
        except (ValueError, AttributeError):
            return {"ok": False, "error": "malformed request"}
        except Exception as e:
            log.exception("admin command failed")
            return {"ok": False, "error": f"internal error ({type(e).__name__})"}

    # -- commands: `cmd_a__b` answers "a.b" ----------------------------------------

    async def cmd_status(self, p: dict[str, Any]) -> dict[str, Any]:
        s, config = self._service, self._service.config.current
        pending = s.pairing.pending
        return {
            "name": s.pc_name,
            "port": s.port,
            "address": lan()[2],
            "lan": config.lan_enabled,
            "dry_run_power": config.dry_run_power,
            "background": self._background(),
            "key_storage": s.key_storage,
            "config_dir": str(s.config_dir),
            "pid": os.getpid(),
            "pairing": {
                "open": s.pairing.is_open,
                "remaining": round(s.pairing.remaining),
                "pending": None
                if pending is None
                else {
                    "name": pending.name,
                    "model": pending.model,
                    "address": pending.address,
                    "code": pending.code,
                    "device_confirmed": pending.device_confirmed,
                },
            },
            "connected": [d for d, x in s.sessions.items() if x.authenticated],
            "runs": s.runs.list(),
            "approvals": [
                {"run": r.id, "agent": r.agent, "req": a.req, "title": a.title, "detail": a.detail}
                for r in s.runs.runs.values()
                for a in r.approvals.values()
            ],
        }

    async def cmd_pair__open(self, p: dict[str, Any]) -> dict[str, Any]:
        self._service.pairing.open()
        self._service.audit.write("pair.open")
        return {"remaining": round(self._service.pairing.remaining)}

    async def cmd_pair__close(self, p: dict[str, Any]) -> None:
        self._service.pairing.close()

    async def cmd_pair__approve(self, p: dict[str, Any]) -> None:
        problem = self._service.pairing.approve(_text(p, "code"))
        self._service.audit.write("pair.approve", matched=problem is None)
        if problem:
            raise AdminError(problem)

    async def cmd_pair__reject(self, p: dict[str, Any]) -> None:
        if not self._service.pairing.reject():
            raise AdminError("no device is waiting to be paired")

    async def cmd_devices(self, p: dict[str, Any]) -> list[dict[str, Any]]:
        live = self._service.sessions
        return [
            {
                "id": d.id,
                "name": d.name,
                "model": d.model,
                "caps": ordered(d.caps),
                "paired_at": d.paired_at,
                "last_seen": d.last_seen,
                "connected": d.id in live and live[d.id].authenticated,
            }
            for d in self._service.devices.all()
        ]

    def _device(self, p: dict[str, Any]) -> str:
        """Accept a unique prefix of the id, as printed by `devices`."""
        given = _text(p, "device").lower()
        found = [d.id for d in self._service.devices.all() if d.id.lower().startswith(given)]
        if len(found) != 1:
            raise AdminError("no such device" if not found else "that id is ambiguous")
        return found[0]

    async def cmd_revoke(self, p: dict[str, Any]) -> None:
        self._service.revoke(self._device(p))

    async def cmd_caps(self, p: dict[str, Any]) -> list[str]:
        device = self._device(p)
        changes = p.get("changes") or {}
        if not isinstance(changes, dict) or not all(isinstance(v, bool) for v in changes.values()):
            raise AdminError("changes must map capabilities to true or false")
        unknown = set(changes) - set(ALL)
        if unknown:
            raise AdminError(f"unknown capability: {', '.join(sorted(unknown))}")
        if changes:
            self._service.set_caps(device, changes)
        current = self._service.devices.get(device)
        return ordered(current.caps) if current else []

    async def cmd_capabilities(self, p: dict[str, Any]) -> dict[str, str]:
        return DESCRIPTIONS

    async def _add_folder(self, kind: str, p: dict[str, Any]) -> dict[str, str]:
        name = p.get("name")
        folder = self._service.config.add_folder(kind, _text(p, "path"), name if isinstance(name, str) else None)
        self._service.audit.write(f"{kind}.add", id=folder.id, path=folder.path)
        return asdict(folder)

    async def _remove(self, kind: str, p: dict[str, Any]) -> None:
        key = _text(p, "id")
        if not self._service.config.remove(kind, key) and not self._service.config.remove(
            kind, str(Path(key).expanduser().resolve())
        ):
            raise AdminError(f"no entry {key!r}")
        self._service.audit.write(f"{kind}.remove", id=key)

    async def cmd_projects(self, p: dict[str, Any]) -> list[dict[str, str]]:
        return [asdict(f) for f in self._service.config.current.projects]

    async def cmd_projects__add(self, p: dict[str, Any]) -> dict[str, str]:
        return await self._add_folder("projects", p)

    async def cmd_projects__remove(self, p: dict[str, Any]) -> None:
        await self._remove("projects", p)
        approved = {f.id for f in self._service.config.current.projects}
        self._stop_runs(lambda run: run.project not in approved)

    def _stop_runs(self, unwanted: Callable[[Run], bool]) -> None:
        for run in list(self._service.runs.runs.values()):
            if run.active and unwanted(run):
                self._service.runs.cancel(run.id, "computer")

    async def cmd_roots(self, p: dict[str, Any]) -> list[dict[str, str]]:
        return [asdict(f) for f in self._service.config.current.file_roots]

    async def cmd_roots__add(self, p: dict[str, Any]) -> dict[str, str]:
        return await self._add_folder("file_roots", p)

    async def cmd_roots__remove(self, p: dict[str, Any]) -> None:
        await self._remove("file_roots", p)

    async def cmd_apps(self, p: dict[str, Any]) -> list[dict[str, Any]]:
        return [asdict(a) for a in self._service.config.current.apps]

    async def cmd_apps__add(self, p: dict[str, Any]) -> dict[str, Any]:
        config = self._service.config
        command, name = p.get("command"), _text(p, "name")
        if not isinstance(command, list) or not command or not all(isinstance(c, str) for c in command):
            raise AdminError("command must be a list of strings")
        extra = {k: p[k] for k in ("icon", "color") if p.get(k)}
        app = App(new_id(name, {a.id for a in config.current.apps}), name, command, **extra)
        config.current.apps.append(app)
        try:
            config.save()
        except ConfigError:
            config.current.apps.remove(app)
            raise
        self._service.audit.write("apps.add", id=app.id)
        return asdict(app)

    async def cmd_apps__remove(self, p: dict[str, Any]) -> None:
        await self._remove("apps", p)

    async def cmd_apps__detect(self, p: dict[str, Any]) -> list[str]:
        """Add programs that were installed since the first start."""
        config = self._service.config
        known = {a.id for a in config.current.apps}
        found = [a for a in await asyncio.to_thread(self._service.platform.detect_apps) if a.id not in known]
        config.current.apps.extend(found)
        config.save()
        return [a.name for a in found]

    async def cmd_agents(self, p: dict[str, Any]) -> list[dict[str, Any]]:
        enabled = self._service.config.current.agents
        return [{**a, "enabled": enabled.get(a["id"], True)} for a in await self._service.runs.describe()]

    async def cmd_agents__enable(self, p: dict[str, Any]) -> None:
        agent, on = _text(p, "agent"), _flag(p, "on")
        if agent not in self._service.runs.adapters:
            raise AdminError("unknown agent")
        self._service.config.current.agents[agent] = on
        self._service.config.save()
        self._service.audit.write("agent.enabled", agent=agent, on=on)
        if not on:
            self._stop_runs(lambda run: run.agent == agent)

    def _run_of(self, p: dict[str, Any]) -> Run:
        return self._service.runs.get(_text(p, "run"))

    async def cmd_run__approve(self, p: dict[str, Any]) -> None:
        self._run_of(p).decide(_text(p, "req"), _flag(p, "allow"), "computer")

    async def cmd_run__cancel(self, p: dict[str, Any]) -> None:
        self._service.runs.cancel(self._run_of(p).id, "computer")

    async def cmd_lan(self, p: dict[str, Any]) -> None:
        await self._service.set_lan(_flag(p, "on"))

    async def cmd_dry_run(self, p: dict[str, Any]) -> None:
        self._service.config.current.dry_run_power = _flag(p, "on")
        self._service.config.save()
        self._service.audit.write("dry_run_power", on=p["on"])

    async def cmd_name(self, p: dict[str, Any]) -> None:
        self._service.config.current.name = _text(p, "name")
        self._service.config.save()

    def _background(self) -> int | None:
        """Changes with the picture, so that a window can tell when to draw it again."""
        try:
            return (self._service.config_dir / BACKGROUND).stat().st_mtime_ns
        except OSError:
            return None

    async def cmd_background__set(self, p: dict[str, Any]) -> None:
        """Keeps a copy. The original may move, and its name and place stay on this computer."""
        source = Path(_text(p, "path"))
        try:
            data = await asyncio.to_thread(import_background, source)
        except ValueError as e:
            raise AdminError(str(e)) from e
        await asyncio.to_thread(write_private, self._service.config_dir / BACKGROUND, data)
        self._service.audit.write("background.set")

    async def cmd_background__remove(self, p: dict[str, Any]) -> None:
        (self._service.config_dir / BACKGROUND).unlink(missing_ok=True)
        self._service.audit.write("background.remove")

    async def cmd_logs(self, p: dict[str, Any]) -> list[dict[str, Any]]:
        count = p.get("count", 50)
        if isinstance(count, bool) or not isinstance(count, int) or not 1 <= count <= 500:
            raise AdminError("count must be 1 to 500")
        return self._service.audit.tail(count)

    async def cmd_stop(self, p: dict[str, Any]) -> None:
        self.stop_requested.set()

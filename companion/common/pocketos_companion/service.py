"""Puts the parts together and owns their lifetime."""

from __future__ import annotations

import asyncio
import logging
import os
import secrets
import socket
from dataclasses import dataclass
from pathlib import Path
from typing import Any

import psutil

from . import __version__, discovery
from .agents.base import AgentAdapter
from .agents.claude import ClaudeAdapter
from .agents.codex import CodexAdapter
from .agents.runs import Run, RunManager
from .assistant import Assistant, Backend, ClaudeBackend, CodexBackend
from .audit import AuditLog
from .config import ConfigStore
from .control import Launcher, Power
from .devices import DeviceStore
from .files import Files
from .identity import load_identity
from .media_watch import MediaWatch
from .monitor import Monitor
from .network import lan
from .pairing import Pairing
from .paths import keyring_service
from .platform_api import Platform, current_platform
from .ratelimit import DeviceLimits, Lockout
from .server import Listener
from .session import Session
from .text import one_line
from .vault import open_vault

log = logging.getLogger(__name__)


@dataclass
class Timing:
    handshake: float = 10
    silence: float = 30
    session: int = 43200


class Service:
    def __init__(
        self,
        config_dir: Path,
        *,
        platform: Platform | None = None,
        adapters: list[AgentAdapter] | None = None,
        backends: list[Backend] | None = None,
        timing: Timing | None = None,
        approval_timeout: float | None = None,
    ) -> None:
        config_dir.mkdir(parents=True, exist_ok=True)
        self.config_dir = config_dir
        self.platform = platform or current_platform()
        self.timing = timing or Timing()
        self.config = ConfigStore(config_dir)
        if self.config.fresh:
            self.config.current.name = one_line(socket.gethostname(), 40)
            self.config.current.apps = self.platform.detect_apps()
            self.config.save()
        self.audit = AuditLog(config_dir / "logs")
        vault = open_vault(config_dir, keyring_service(config_dir))
        self.key_storage = vault.where
        self.identity = load_identity(config_dir, vault)
        self.devices = DeviceStore(config_dir, vault)
        self.decoy_secret = secrets.token_bytes(32)
        self.lockout = Lockout()
        self.pairing = Pairing()
        self.monitor = Monitor(self.platform)
        self.media = MediaWatch(self.platform)
        self.files = Files(self.config)
        self.power = Power(self.platform, self.config, self.audit)
        self.launcher = Launcher(self.platform, self.config, self.audit)
        if adapters is None:
            adapters = [ClaudeAdapter(), CodexAdapter()]
        extra = {} if approval_timeout is None else {"approval_timeout": approval_timeout}
        self.runs = RunManager(self.config, self.audit, adapters, **extra)
        self.runs.notify = self._notify
        chat_folder = config_dir / "assistant"
        if backends is None:
            backends = []
            for a in adapters:
                if isinstance(a, ClaudeAdapter):
                    backends.append(ClaudeBackend(a, chat_folder))
                elif isinstance(a, CodexAdapter):
                    backends.append(CodexBackend(a, chat_folder))
        self.assistant = Assistant(self.config, self.audit, backends, chat_folder)
        self.sessions: dict[str, Session] = {}
        self.closing = False
        self._limits: dict[str, DeviceLimits] = {}
        self._listener = self._new_listener()
        self._old_listeners: list[Listener] = []
        self._discovery: asyncio.DatagramTransport | None = None
        self._network_lock = asyncio.Lock()

    # -- facts ------------------------------------------------------------------

    @property
    def pc_name(self) -> str:
        return one_line(self.config.current.name or socket.gethostname(), 40)

    @property
    def port(self) -> int:
        return self._listener.port

    def info(self) -> dict[str, Any]:
        macs, broadcast, _ = lan()
        gpu = self.platform.gpu()
        features = {**self.platform.features(), "gpu": gpu.name is not None}
        return {
            "name": self.pc_name,
            "os": self.platform.name,
            "os_version": self.platform.os_version(),
            "cpu": self.platform.cpu_name(),
            "cores": psutil.cpu_count(logical=False) or psutil.cpu_count(),
            "ram_total": psutil.virtual_memory().total,
            "gpu": gpu.name,
            "macs": macs,
            "broadcast": broadcast,
            "companion_version": __version__,
            "features": features,
            "dry_run": self.config.current.dry_run_power,
        }

    def _describe(self) -> dict[str, Any]:
        return {
            "pocketos": 1,
            "pc_id": self.identity.pc_id,
            "name": self.pc_name,
            "os": self.platform.name,
            "port": self.port,
        }

    # -- sessions -----------------------------------------------------------------

    def _new_listener(self) -> Listener:
        return Listener(
            self._connected,
            self.identity.ssl_context(),
            lambda address: self.audit.write("link.dropped", throttle=address, address=address),
        )

    async def _connected(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter, address: str) -> None:
        session = Session(self, reader, writer, address)
        try:
            await session.serve()
        finally:
            if self.sessions.get(session.device_id) is session:
                del self.sessions[session.device_id]
                self.assistant.drop_device(session.device_id)

    def register(self, session: Session) -> None:
        """One live connection per device: the newest. An older one is usually a
        dead link that has not timed out yet."""
        old = self.sessions.get(session.device_id)
        self.sessions[session.device_id] = session
        if old is not None:
            old.end("")

    def close_sessions(self, device_id: str, bye: str) -> None:
        session = self.sessions.get(device_id)
        if session is not None:
            session.end(bye)

    def limits_for(self, device_id: str) -> DeviceLimits:
        return self._limits.setdefault(device_id, DeviceLimits())

    def _notify(self, run: Run, title: str, body: str, level: str) -> None:
        note = {"id": f"{run.id}-{run.log.last_n}", "title": title, "body": body, "level": level, "app": run.agent}
        for session in self.sessions.values():
            if session.authenticated and not session.outbox.attached(run.id):
                session.outbox.notice("agent.use", note)

    # -- changes made by the user -----------------------------------------------------

    def revoke(self, device_id: str) -> bool:
        if not self.devices.remove(device_id):
            return False
        self._limits.pop(device_id, None)
        self.close_sessions(device_id, "auth")
        self.audit.write("device.revoked", device=device_id)
        return True

    def set_caps(self, device_id: str, changes: dict[str, bool]) -> bool:
        if self.devices.set_caps(device_id, changes) is None:
            return False
        self.audit.write("device.caps", device=device_id, changes=changes)
        session = self.sessions.get(device_id)
        if session is not None:
            session.caps_changed()
        return True

    async def set_lan(self, enabled: bool) -> None:
        async with self._network_lock:
            if enabled == self.config.current.lan_enabled:
                return
            port = self.port
            await self._stop_listening()
            self.config.current.lan_enabled = enabled
            self.config.save()
            if not enabled:
                for session in list(self.sessions.values()):
                    if not session.address.startswith("127."):
                        session.end("")
            self._old_listeners.append(self._listener)
            self._listener = self._new_listener()
            await self._listen(port)
            self.audit.write("lan", enabled=enabled)

    # -- life cycle ----------------------------------------------------------------------

    async def _listen(self, port: int) -> None:
        on_lan = self.config.current.lan_enabled
        await self._listener.start("0.0.0.0" if on_lan else "127.0.0.1", port)
        if on_lan:
            try:
                self._discovery = await discovery.start(self._describe)
            except OSError as e:
                log.warning("discovery is off: %s", e)

    async def _stop_listening(self) -> None:
        if self._discovery is not None:
            self._discovery.close()
            self._discovery = None
        await self._listener.stop()

    async def start(self) -> None:
        await self._listen(self.config.current.port)
        self.audit.write("service.start", version=__version__, pid=os.getpid(), lan=self.config.current.lan_enabled)

    async def stop(self) -> None:
        self.closing = True
        await self._stop_listening()
        self.pairing.close()
        for session in list(self.sessions.values()):
            session.end("")
        for listener in (*self._old_listeners, self._listener):
            await listener.wait_connections(3)
        await self.assistant.close()
        await self.runs.close()
        await self.launcher.close()
        await self.media.close()
        self.audit.write("service.stop")

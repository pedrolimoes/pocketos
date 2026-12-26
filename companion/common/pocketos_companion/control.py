"""Launching, input, power and macros."""

from __future__ import annotations

import asyncio
import logging
import secrets
import time
from collections.abc import Callable
from typing import Any

from .audit import AuditLog
from .config import App, ConfigStore, Macro
from .errors import RpcError
from .platform_api import BUTTONS, Platform

log = logging.getLogger(__name__)
CONFIRM_SECONDS = 15
POWER_ACTIONS = ("lock", "sleep", "restart", "shutdown")
MAX_MACRO_SECONDS = 60


class HeldInput:
    """Mouse buttons one connection holds down; released when it goes away."""

    def __init__(self, platform: Platform) -> None:
        self._platform = platform
        self.buttons: set[str] = set()

    def button(self, button: str, action: str) -> None:
        if action in ("click", "double"):
            for _ in range(2 if action == "double" else 1):
                self._platform.button(button, True)
                self._platform.button(button, False)
            self.buttons.discard(button)
        elif action == "down":
            self._platform.button(button, True)
            self.buttons.add(button)
        else:
            self.buttons.discard(button)
            self._platform.button(button, False)

    def release(self) -> None:
        for button in BUTTONS:
            if button in self.buttons:
                try:
                    self._platform.button(button, False)
                except RpcError:
                    log.warning("could not release the %s mouse button", button)
        self.buttons.clear()


class Power:
    def __init__(
        self, platform: Platform, config: ConfigStore, audit: AuditLog, clock: Callable[[], float] = time.monotonic
    ) -> None:
        self._platform, self._config, self._audit, self._clock = platform, config, audit, clock
        self._pending: dict[str, tuple[str, str, float]] = {}  # device -> token, action, deadline

    async def _run(self, device: str, action: str) -> bool:
        dry = self._config.current.dry_run_power
        self._audit.write("power", device=device, action=action, dry_run=dry)
        if not dry:
            await asyncio.to_thread(self._platform.power, action)
        return dry

    async def request(self, device: str, action: str) -> dict[str, Any]:
        if not self._platform.features().get("power"):
            raise RpcError("unsupported", "power control is not supported on this computer")
        if action == "lock":
            return {"done": True, "dry_run": await self._run(device, action)}
        token = secrets.token_hex(8)
        self._pending[device] = (token, action, self._clock() + CONFIRM_SECONDS)
        return {"confirm": token, "expires_in": CONFIRM_SECONDS}

    async def confirm(self, device: str, token: str) -> dict[str, Any]:
        # Any attempt uses the request up, so a token cannot be guessed twice.
        expected, action, deadline = self._pending.pop(device, ("", "", 0.0))
        if not expected or self._clock() > deadline or not secrets.compare_digest(expected, token):
            raise RpcError("confirm_required", "the confirmation is not valid any more; start again")
        return {"done": True, "dry_run": await self._run(device, action)}


class Launcher:
    def __init__(self, platform: Platform, config: ConfigStore, audit: AuditLog) -> None:
        self._platform, self._config, self._audit = platform, config, audit
        self._macro: asyncio.Task[None] | None = None

    @staticmethod
    def _listing(items: list[App] | list[Macro]) -> list[dict[str, str]]:
        return [{"id": i.id, "name": i.name[:40], "icon": i.icon, "color": i.color} for i in items[:60]]

    def apps(self) -> list[dict[str, str]]:
        return self._listing(self._config.current.apps)

    def macros(self) -> list[dict[str, str]]:
        return self._listing(self._config.current.macros)

    async def launch(self, device: str, app_id: str) -> None:
        app = next((a for a in self._config.current.apps if a.id == app_id), None)
        if app is None:
            raise RpcError("not_found", "that app is not approved")
        self._audit.write("app.launch", device=device, app=app.id)
        await asyncio.to_thread(self._platform.launch, app)

    def run_macro(self, device: str, macro_id: str) -> None:
        macro = next((m for m in self._config.current.macros if m.id == macro_id), None)
        if macro is None:
            raise RpcError("not_found", "unknown macro")
        if self._macro is not None and not self._macro.done():
            raise RpcError("busy", "another macro is running")
        self._audit.write("macro.run", device=device, macro=macro.id)
        self._macro = asyncio.create_task(self._play(device, macro))

    async def _play(self, device: str, macro: Macro) -> None:
        try:
            async with asyncio.timeout(MAX_MACRO_SECONDS):
                for step in macro.steps:
                    await self._step(device, step)
        except TimeoutError:
            self._audit.write("macro.failed", macro=macro.id, reason="took too long")
        except RpcError as e:
            self._audit.write("macro.failed", macro=macro.id, reason=e.msg)
        except Exception as e:
            log.exception("macro failed")
            self._audit.write("macro.failed", macro=macro.id, reason=type(e).__name__)

    async def _step(self, device: str, step: dict[str, Any]) -> None:
        if "launch" in step:
            await self.launch(device, step["launch"])
        elif "key" in step:
            self._platform.press_key(step["key"], step.get("mods", []))
        elif "text" in step:
            self._platform.type_text(step["text"])
        elif "delay" in step:
            await asyncio.sleep(step["delay"] / 1000)
        elif "media" in step:
            await self._platform.media_command(step["media"])
        elif "volume" in step:
            await asyncio.to_thread(self._platform.volume, step["volume"], None)

    async def close(self) -> None:
        if self._macro is not None and not self._macro.done():
            self._macro.cancel()
            await asyncio.gather(self._macro, return_exceptions=True)

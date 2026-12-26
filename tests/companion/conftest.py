"""Shared fixtures. The first lines make sure no test can touch the real setup."""

from __future__ import annotations

import os

os.environ["POCKETOS_FORBID_POWER"] = "1"
os.environ["POCKETOS_KEYRING_SERVICE"] = "off"

import asyncio
import contextlib
import secrets
from collections.abc import AsyncIterator, Awaitable, Callable
from pathlib import Path
from typing import Any

import pytest
from PIL import Image

from pocketos_companion import paths
from pocketos_companion.agents.base import AgentAdapter, AgentInfo, Message, RunHandle, Session, Usage
from pocketos_companion.assistant import Backend, Exchange
from pocketos_companion.capabilities import ALL, default_caps
from pocketos_companion.config import App
from pocketos_companion.devices import Device
from pocketos_companion.errors import RpcError
from pocketos_companion.platform_api import Gpu, MediaState, Platform, Window, guard_power
from pocketos_companion.service import Service, Timing
from pocketos_companion.testclient import Client, Credentials

_REAL_CONFIG = paths.default_config_dir()


@pytest.fixture(autouse=True)
def isolated(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    monkeypatch.setenv("POCKETOS_CONFIG_DIR", str(tmp_path / "config"))
    monkeypatch.setenv("POCKETOS_FORBID_POWER", "1")
    monkeypatch.setenv("POCKETOS_KEYRING_SERVICE", "off")
    assert paths.resolve_config_dir() != _REAL_CONFIG


class FakePlatform(Platform):
    name = "windows"

    def __init__(self) -> None:
        self.calls: list[tuple[Any, ...]] = []
        self.volume_state = (40, False)
        self.clipboard = "hello"
        self.media = MediaState(
            available=True, title="Song", artist="Band", app="Player", playing=True, position=10.0, duration=200.0,
            art_id="art1", can={"play": True},
        )  # fmt: skip
        self.art: bytes | None = None

    def features(self) -> dict[str, bool]:
        return dict.fromkeys(super().features(), True)

    def gpu(self) -> Gpu:
        return Gpu(name="Fake GPU", load=12.0, temp=50.0)

    def move(self, dx: int, dy: int) -> None:
        self.calls.append(("move", dx, dy))

    def button(self, button: str, down: bool) -> None:
        self.calls.append(("button", button, down))

    def scroll(self, dy: float, dx: float) -> None:
        self.calls.append(("scroll", dy, dx))

    def type_text(self, text: str) -> None:
        self.calls.append(("text", text))

    def press_key(self, key: str, mods: Any) -> None:
        self.calls.append(("key", key, tuple(mods)))

    def volume(self, level: int | None, muted: bool | None) -> tuple[int, bool]:
        self.volume_state = (
            self.volume_state[0] if level is None else level,
            self.volume_state[1] if muted is None else muted,
        )
        return self.volume_state

    def windows(self) -> list[Window]:
        return [Window("a1", "Title \x1b[31m\u202eevil", "app", True)] + [Window(f"b{i}", "W" * 300, "x", False) for i in range(40)]

    def focus(self, window_id: str) -> None:
        if window_id != "a1":
            raise RpcError("not_found", "no such window")
        self.calls.append(("focus", window_id))

    def power(self, action: str) -> None:
        self.calls.append(("power", action))
        guard_power()

    def clipboard_get(self) -> str:
        return self.clipboard

    def clipboard_set(self, text: str) -> None:
        self.clipboard = text

    def screenshot(self) -> Image.Image:
        return Image.new("RGB", (1920, 1080), (255, 0, 0))

    def launch(self, app: App) -> None:
        self.calls.append(("launch", app.id))

    def detect_apps(self) -> list[App]:
        return [App("browser", "Browser", ["browser.exe"], "globe", "#3b82f6")]

    async def media_state(self) -> MediaState:
        return self.media

    async def media_command(self, cmd: str) -> None:
        self.calls.append(("media", cmd))

    async def media_art(self, art_id: str) -> bytes | None:
        return self.art


Script = Callable[[RunHandle, str], Awaitable[bool]]


class FakeAgent(AgentAdapter):
    """An adapter whose behaviour is a coroutine given by the test."""

    id = "claude"
    name = "Fake Agent"

    def __init__(self) -> None:
        self.script: Script = self.echo
        self.started: list[tuple[str, str, str | None]] = []
        self.reason: str | None = None

    async def echo(self, run: RunHandle, prompt: str) -> bool:
        run.set_session("s-1")
        run.text(f"you said {prompt}")
        run.result(duration_ms=5, text="ok")
        return True

    async def info(self) -> AgentInfo:
        return AgentInfo(self.reason is None, self.reason, "1.0")

    async def sessions(self, path: str) -> list[Session]:
        return [Session(f"s-{i}", "Title", 1000 - i) for i in range(30)]

    async def history(self, path: str, session: str) -> list[Message]:
        return [Message("user" if i % 2 == 0 else "agent", f"{i} " + "\"\n\u00e9" * 2000) for i in range(30)]

    async def run(self, run: RunHandle, path: str, prompt: str, session: str | None) -> bool:
        self.started.append((path, prompt, session))
        return await self.script(run, prompt)

    async def usage(self) -> Usage:
        return Usage(False, "not reported yet")


class FakeBackend(Backend):
    id, name = "claude", "Fake"

    def __init__(self) -> None:
        self.seen: list[tuple[str, str | None, str | None]] = []
        self.hang = False

    async def status(self) -> tuple[bool, str | None, list[str]]:
        return True, None, ["default", "small"]

    async def ask(self, exchange: Exchange, text: str, session: str | None, model: str | None) -> bool:
        self.seen.append((text, session, model))
        exchange.set_session("chat-1")
        exchange.text("answer")
        if self.hang:
            await exchange.cancelled.wait()
            return False
        return True


@pytest.fixture
def platform() -> FakePlatform:
    return FakePlatform()


@pytest.fixture
def agent() -> FakeAgent:
    return FakeAgent()


@pytest.fixture
def backend() -> FakeBackend:
    return FakeBackend()


@pytest.fixture
def timing() -> Timing:
    return Timing(handshake=3, silence=30, session=3600)


@pytest.fixture
async def service(
    tmp_path: Path, platform: FakePlatform, agent: FakeAgent, backend: FakeBackend, timing: Timing
) -> AsyncIterator[Service]:
    s = Service(tmp_path / "config", platform=platform, adapters=[agent], backends=[backend], timing=timing)
    s.config.current.port = 0
    await s.start()
    yield s
    await s.stop()


def add_device(service: Service, caps: set[str] | None = None) -> Credentials:
    device = Device(secrets.token_hex(16), "Test", "test", secrets.token_bytes(32), default_caps() if caps is None else caps, 1)
    service.devices.put(device)
    return Credentials(device.id, service.identity.fingerprint, device.secret)


Connect = Callable[..., Awaitable[Client]]


@pytest.fixture
async def connect(service: Service) -> AsyncIterator[Connect]:
    clients: list[Client] = []

    async def go(caps: set[str] | None = None, creds: Credentials | None = None, **kw: Any) -> Client:
        client = Client("127.0.0.1", service.port, creds or add_device(service, caps), **kw)
        await client.connect()
        await client.authenticate()
        clients.append(client)
        return client

    yield go
    for c in clients:
        with contextlib.suppress(Exception):
            await c.close()


@pytest.fixture
async def client(connect: Connect) -> Client:
    """A connected device that may do everything."""
    return await connect(set(ALL))


@pytest.fixture
def project(service: Service, tmp_path: Path) -> str:
    folder = tmp_path / "project"
    folder.mkdir()
    return service.config.add_folder("projects", str(folder)).id


async def until(condition: Callable[[], Any], timeout: float = 5) -> Any:
    async with asyncio.timeout(timeout):
        while not (value := condition()):
            await asyncio.sleep(0.01)
    return value

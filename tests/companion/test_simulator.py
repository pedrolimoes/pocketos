"""The real simulator against the real service over real TLS.

Only the desktop and the agent are fakes, so nothing on this computer moves.
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import re
import socket
import sys
import time
from collections.abc import AsyncIterator, Awaitable, Callable
from pathlib import Path
from typing import Any

import pytest
from conftest import FakeAgent, FakePlatform, until

from PIL import Image

from pocketos_companion import network, router
from pocketos_companion.admin import AdminServer
from pocketos_companion.agents.base import RunHandle
from pocketos_companion.capabilities import ALL
from pocketos_companion.config import Macro
from pocketos_companion.identity import create_identity
from pocketos_companion.service import Service

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/e2e"))
from sim import EXE, Sim  # noqa: E402

pytestmark = pytest.mark.skipif(not EXE.exists(), reason="simulator not built: python scripts/build_sim.py")
ICONS = {
    name: bytes.fromhex(code.replace("\\x", "")).decode()
    for name, code in re.findall(r'#define ICON_(\w+)\s+"((?:\\x[0-9A-Fa-f]{2})+)"', (ROOT / "assets/generated/icons.h").read_text())
}
Do = Callable[..., Awaitable[list[str]]]


@pytest.fixture
async def sim(service: Service, tmp_path: Path) -> AsyncIterator[Sim]:
    """A simulator that has paired itself through its own screens."""
    s = await asyncio.to_thread(Sim, tmp_path / "state", tmp_path / "shots")
    try:
        await run(s, "open devices", "wait 200", "tap_text Add computer", "wait 200", "scroll_to Enter address", "tap_text Enter address", "wait 300")
        service.pairing.open()
        await run(s, f"type :{service.port}", "tap_text Next", "wait_text 8000 Yes, it matches")
        pending = await until(lambda: service.pairing.pending)
        assert pending.code in [re.sub(r"\D", "", t) for t in await asyncio.to_thread(s.texts)]
        await run(s, "tap_text Yes, it matches")
        assert service.pairing.approve(pending.code) is None
        await run(s, "wait_text 8000 is ready to use.", "tap_text Done")
        await until(lambda: any(x.authenticated for x in service.sessions.values()), 15)
        yield s
    finally:
        await asyncio.to_thread(s.close)


async def run(s: Sim, *commands: str) -> list[str]:
    await asyncio.to_thread(s.do, *commands)
    return await asyncio.to_thread(s.texts)


def allow_all(service: Service) -> str:
    device = service.devices.all()[0].id
    service.set_caps(device, dict.fromkeys(ALL, True))
    return device


def test_search_uses_the_network_with_the_internet(tmp_path: Path) -> None:
    """Virtual adapters must not swallow the search, nor may one lost packet."""
    primary = network._primary_ipv4()
    if primary is None:
        pytest.skip("this computer has no network")
    answer = {"pocketos": 1, "pc_id": "a" * 32, "name": "Test Mac", "os": "macos", "port": 47811}
    asked: list[str] = []
    s = Sim(tmp_path / "state", tmp_path / "shots")
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as pc:
            pc.bind(("0.0.0.0", 0))
            pc.settimeout(0.1)
            s.do(f"search_port {pc.getsockname()[1]}", "search")
            end, first = time.monotonic() + 10, 0.0
            while time.monotonic() < end and primary not in asked:
                try:
                    query, sender = pc.recvfrom(64)
                except TimeoutError:
                    continue
                assert query == b"POCKETOS?1"
                first = first or time.monotonic()
                if sender[0] != primary or time.monotonic() - first < 0.3:
                    continue  # the first round is lost
                asked.append(sender[0])
                pc.sendto(json.dumps(answer).encode(), sender)
        assert primary in asked
        s.do("wait 4000")
        assert sum(x.startswith("found Test Mac at ") for x in s.cmd("dump")) == 1
    finally:
        s.close()


def test_wait_text_goes_on_when_the_text_appears(tmp_path: Path) -> None:
    s = Sim(tmp_path / "state", tmp_path / "shots")
    try:
        s.do("open agents")
        start = time.monotonic()
        s.do("wait_text 15000 Agent Hub", "wait 1", "dump")
        assert time.monotonic() - start < 7
    finally:
        s.close()


async def test_control_through_the_screens(service: Service, sim: Sim, platform: FakePlatform) -> None:
    calls = platform.calls
    # Not allowed by default: the tile explains itself and nothing is sent.
    await run(sim, "open pc", "wait_text 5000 Touchpad", "tap_text Touchpad", "wait_text 2000 Not allowed yet", "tap_text OK", "wait 300")
    assert not calls
    service.config.current.macros.append(Macro("m1", "My macro", [{"key": "f9"}, {"text": "hi"}]))
    service.config.current.dry_run_power = False
    allow_all(service)
    await run(sim, "wait 500")

    # touchpad: tap, move, scroll strip, held button
    await run(sim, "tap_text Touchpad", "wait 400", "tap 90 150", "wait 400")
    await until(lambda: ("button", "left", False) in calls)
    calls.clear()
    await run(sim, "drag 60 120 140 160 300", "wait 300")
    await until(lambda: any(c[0] == "move" for c in calls))
    assert sum(c[1] for c in calls if c[0] == "move") > 60
    assert not any(c[0] == "button" for c in calls)  # a movement is not a click
    calls.clear()
    await run(sim, "drag 212 120 212 180 300", "wait 300")
    await until(lambda: any(c[0] == "scroll" for c in calls))
    calls.clear()
    await run(sim, "tap_text Right", "wait 200")
    await until(lambda: ("button", "right", False) in calls)
    assert calls[0] == ("button", "right", True)

    # keyboard
    calls.clear()
    await run(sim, "back", "wait 300", "tap_text Keyboard", "wait 400", "tap_text Esc", "wait 100", "tap_text Copy", "wait 200")
    await until(lambda: len(calls) == 2)
    assert calls == [("key", "esc", ()), ("key", "c", ("ctrl",))]
    calls.clear()
    await run(sim, "tap_text Type text", "wait 400", "type Ol\u00e1 mundo", "tap_text Send", "wait 300")
    await until(lambda: ("text", "Ol\u00e1 mundo") in calls)

    # macro, clipboard, windows
    calls.clear()
    await run(sim, "back", "wait 300", "tap_text Macros", "wait_text 3000 My macro", "tap_text My macro", "wait 300")
    await until(lambda: ("text", "hi") in calls)
    assert calls[0][:2] == ("key", "f9")
    await run(sim, "back", "wait 300", "tap_text Clipboard", "wait_text 3000 hello", "tap_text Send text", "wait 300", "type from device", "tap_text Copy")
    await until(lambda: platform.clipboard == "from device")
    texts = await run(sim, "wait 500", "back", "wait 300", "tap_text Windows", "wait 700")
    assert not any("\u202e" in t or "\x1b" in t for t in texts)

    # a deck: data on the device, keys on the computer
    calls.clear()
    await run(sim, "open decks", "wait 300", "tap_text Code editor", "wait 300", "tap_text Save", "wait 200")
    await until(lambda: calls)
    assert calls == [("key", "s", ("ctrl",))]
    await run(sim, "open pc", "wait 300")

    # power needs the second step
    calls.clear()
    await run(sim, "back", "wait 300", "tap_text Power", "wait 400", "tap_text Restart", "wait_text 3000 Restart computer?")
    assert not calls
    await run(sim, "tap_text Cancel", "wait 300")
    assert not calls
    await run(sim, "tap_text Lock", "wait 300")
    await until(lambda: ("power", "lock") in calls)


async def test_a_rebuild_waits_for_the_finger(service: Service, sim: Sim) -> None:
    """The screen is rebuilt when a permission changes. A tile that is held then still works."""
    device = service.devices.all()[0].id
    await run(sim, "open pc", "wait_text 5000 Touchpad", "wait 1000")
    await asyncio.to_thread(sim.do, "hold 120 190 900")  # not run(): reading the screen waits for the release
    await asyncio.sleep(0.3)
    service.set_caps(device, {"clipboard.sync": True})
    await run(sim, "wait_text 3000 Not allowed yet", "tap_text OK", "wait 400", "tap_text Clipboard", "wait_text 3000 Send text")


async def test_background_picture(service: Service, sim: Sim, tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    await run(sim, "open settings", "wait 300", "scroll_to Appearance", "tap_text Appearance", "wait 300", "scroll_to Picture", "shot look")
    await run(sim, "tap_text Picture", "wait 300")  # opens even though there is nothing to show yet
    await run(sim, "tap_text Get picture", "wait_text 5000 No background is chosen on the computer yet.", "shot none")
    white = Image.new("RGB", (640, 480), (255, 255, 255))
    white.paste((40, 90, 220), (0, 240, 640, 480))
    white.save(tmp_path / "p.png")
    admin = AdminServer(service)
    await admin.cmd_background__set({"path": str(tmp_path / "p.png")})
    await run(sim, "tap_text Get picture", "wait_text 8000 Get it again", "shot got", "expect_setting wallpaper picture")
    with Image.open(tmp_path / "shots/got.png") as shot:  # the home screen stays hidden behind the app
        assert max(shot.convert("RGB").getpixel((4, 316))) < 60 and max(shot.convert("RGB").getpixel((60, 4))) < 60
    sizes = [f.stat().st_size for f in (tmp_path / "state").rglob("wall-*.bin")]
    assert sizes == [240 * 320 * 2] * 2
    await run(sim, "wait 2500", "home", "wait 500", "shot home")
    with Image.open(tmp_path / "shots/home.png") as shot:
        above, below = shot.convert("RGB").getpixel((2, 100)), shot.convert("RGB").getpixel((2, 300))
    assert max(above) - min(above) < 12 and 90 < above[0] < 140  # white, darkened enough for white text
    assert below[2] > below[0] + 50

    # The connection drops between the two pictures: the page says so and the old picture stays.
    loop, real = asyncio.get_running_loop(), router.cover

    def drop(data: bytes, w: int, h: int) -> bytes:
        if w > h:
            for session in list(service.sessions.values()):
                loop.call_soon_threadsafe(session.end, "")
        return real(data, w, h)

    monkeypatch.setattr(router, "cover", drop)
    files = {f: f.read_bytes() for f in (tmp_path / "state").rglob("wall-*.bin")}
    white.paste((0, 0, 0), (0, 0, 640, 480))
    white.save(tmp_path / "p.png")
    await admin.cmd_background__set({"path": str(tmp_path / "p.png")})
    await run(sim, "open settings", "wait 400", "tap_text Get it again")
    texts = await run(sim, "wait_text 9000 onnection", "shot lost")
    assert "Getting the picture" not in texts
    assert files == {f: f.read_bytes() for f in files}

    await run(sim, "set orientation landscape", "apply", "wait 300", "home", "wait 500", "shot wide")
    with Image.open(tmp_path / "shots/wide.png") as shot:
        assert shot.size[0] > shot.size[1]
        assert max(shot.convert("RGB").getpixel((2, 60))) > 90


async def test_media_and_assistant(service: Service, sim: Sim, platform: FakePlatform) -> None:
    texts = await run(sim, "open media", "wait_text 5000 Song", "shot media")
    assert any("Band" in t for t in texts)
    await run(sim, f"tap_text {ICONS['PAUSE']}", "wait 300", f"tap_text {ICONS['SKIP_FORWARD']}", "wait 300")
    await until(lambda: ("media", "next") in platform.calls)
    assert ("media", "toggle") in platform.calls

    await run(sim, "open assistant", "wait 300", "tap_text New chat", "wait 300", "tap_text Write a message", "wait 300", "type hello", "tap_text Send", "wait_text 5000 answer")
    texts = await run(sim, "wait 300", "back", "wait 300")
    assert "hello" in texts  # the chat is in the list


async def test_agent_survives_a_lost_link(service: Service, sim: Sim, agent: FakeAgent, project: str) -> None:
    allow_all(service)
    resume, answers = asyncio.Event(), []

    async def script(handle: RunHandle, prompt: str) -> bool:
        handle.set_session("s-1")
        handle.text("before the gap")
        await resume.wait()
        handle.text(" and during it")
        answers.append(await handle.approve("Run tests?", "pytest -q --hidden-flag"))
        handle.result(duration_ms=5, tokens_in=10, tokens_out=2, text="ok")
        return True

    agent.script = script
    await run(sim, "open agents", "wait_text 8000 New prompt", "wait_text 5000 project", "wait 600", "scroll_to New prompt", "tap_text New prompt", "wait 400", "type do it", "tap_text Send", "wait_text 5000 before the gap")
    for session in list(service.sessions.values()):
        session.end("")
    resume.set()
    texts = await run(sim, "wait_text 25000 Allow once")
    assert "before the gap and during it" in texts
    assert "pytest -q --hidden-flag" in texts
    await run(sim, "tap_text Deny", "wait_text 5000 Finished")
    assert answers == [False]
    assert agent.started[0][1] == "do it"


async def test_revoked_device_is_told(service: Service, sim: Sim) -> None:
    service.revoke(service.devices.all()[0].id)
    texts: Any = await run(sim, "open pc", "wait 2500")
    assert not any(x.authenticated for x in service.sessions.values())
    assert "Touchpad" not in texts


async def test_forget_the_computer(service: Service, sim: Sim) -> None:
    """Its page is closed and told about the change at once; it must not draw itself again."""
    await run(sim, "wait 500", "expect Computers", "tap 120 90", "wait_text 3000 Forget computer", "tap_text Forget computer", "wait 300", "tap_text Forget")
    await run(sim, "wait_text 5000 No computers paired")


@pytest.mark.parametrize("taken", [False, True], ids=["old_address_dead", "old_address_taken"])
async def test_finds_the_computer_at_its_new_address(service: Service, sim: Sim, taken: bool) -> None:
    """Search answers are not trusted: a stranger that claims to be the computer learns nothing."""
    strangers: list[bytes] = []

    async def stranger(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        with contextlib.suppress(OSError):
            strangers.append(await reader.read(100))
        writer.close()

    class Answers(asyncio.DatagramProtocol):
        def connection_made(self, transport: Any) -> None:
            self.transport = transport

        def datagram_received(self, data: bytes, addr: Any) -> None:
            for port in (fake.sockets[0].getsockname()[1], service.port):
                self.transport.sendto(json.dumps({**service._describe(), "port": port}).encode(), addr)

    context = create_identity().ssl_context()
    old = service.port
    await service._stop_listening()
    service._old_listeners.append(service._listener)
    servers = [await asyncio.start_server(stranger, "127.0.0.1", 0, ssl=context)]
    fake = servers[0]
    if taken:
        servers.append(await asyncio.start_server(stranger, "127.0.0.1", old, ssl=context))
    service._listener = service._new_listener()
    await service._listen(0)
    assert service.port != old
    search, _ = await asyncio.get_running_loop().create_datagram_endpoint(Answers, local_addr=("127.0.0.1", 0))
    try:
        await run(sim, f"search_port {search.get_extra_info('sockname')[1]}")
        for session in list(service.sessions.values()):
            session.end("")
        await until(lambda: not service.sessions, 5)
        await until(lambda: any(x.authenticated for x in service.sessions.values()), 25)
        assert len(strangers) >= len(servers) and not any(strangers)
        texts = await run(sim, "wait 500", "tap 120 90", "wait_text 3000 Forget computer")
        assert f"127.0.0.1:{service.port}" in texts and "Connected" in texts
    finally:
        search.close()
        for server in servers:
            server.close()

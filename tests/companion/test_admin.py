"""The admin channel and the command line on top of it."""

from __future__ import annotations

import asyncio
import json
import secrets
from collections.abc import AsyncIterator
from pathlib import Path

import pytest
from conftest import Connect, FakeAgent, until

from pocketos_companion.admin import AdminServer
from pocketos_companion.admin_client import AdminClient, AdminFailure, NotRunning
from pocketos_companion.cli import main
from pocketos_companion.service import Service
from pocketos_companion.testclient import Client, Credentials


@pytest.fixture
async def admin(service: Service) -> AsyncIterator[AdminServer]:
    server = AdminServer(service)
    await server.start()
    yield server
    await server.stop()


async def cli(service: Service, *args: str) -> int:
    return await asyncio.to_thread(main, ["--config-dir", str(service.config_dir), *args])


def info(service: Service) -> dict[str, object]:
    return json.loads((service.config_dir / "admin.json").read_text())


@pytest.mark.parametrize(
    "first",
    [b'{"token":"wrong"}\n', b'{"token":null}\n', b"[]\n", b"\n", b"GET / HTTP/1.1\r\n", b'{"token":"\xc3\xa9"}\n', b"x" * 70000],
)
async def test_token_is_required(service: Service, admin: AdminServer, first: bytes) -> None:
    reader, writer = await asyncio.open_connection("127.0.0.1", info(service)["port"])
    writer.write(first + b'{"cmd":"status"}\n')
    try:
        assert await asyncio.wait_for(reader.read(), 6) == b""
    except ConnectionError:
        pass
    writer.close()


async def test_token_changes_and_is_removed(service: Service) -> None:
    tokens = set()
    for _ in range(2):
        server = AdminServer(service)
        await server.start()
        assert server._server is not None and server._server.sockets[0].getsockname()[0] == "127.0.0.1"
        tokens.add(info(service)["token"])
        await server.stop()
    assert len(tokens) == 2 and not (service.config_dir / "admin.json").exists()
    with pytest.raises(NotRunning):
        AdminClient(service.config_dir)


async def test_commands_report_problems(service: Service, admin: AdminServer) -> None:
    def work() -> None:
        with AdminClient(service.config_dir) as a:
            assert a.call("status")["lan"] is False
            for command, params in [
                ("nope", {}), ("caps", {"device": "x"}), ("projects.add", {"path": "Z:/missing"}), ("lan", {"on": "yes"}),
                ("pair.approve", {"code": "123456"}), ("agents.enable", {"agent": "x", "on": True}), ("logs", {"count": 0}),
                ("apps.add", {"name": "X", "command": "calc"}), ("apps.add", {"name": "X", "command": ["x"], "icon": "skull"}),
            ]:  # fmt: skip
                with pytest.raises(AdminFailure):
                    a.call(command, **params)

    await asyncio.to_thread(work)
    assert [a.id for a in service.config.current.apps] == ["browser"]


async def test_pairing_from_the_command_line(service: Service, admin: AdminServer, capsys: pytest.CaptureFixture[str]) -> None:
    assert await cli(service, "pair", "--approve", "000000") == 1  # not open: nobody is waiting
    assert await cli(service, "pair", "--open") == 0
    device = Client("127.0.0.1", service.port, Credentials(secrets.token_hex(16)))
    await device.connect()
    codes: list[str] = []

    async def compare(code: str) -> bool:
        codes.append(code)
        await until(lambda: service.pairing.pending)
        return True

    pairing = asyncio.create_task(device.pair(compare))
    await until(lambda: codes)
    wrong = f"{(int(codes[0]) + 1) % 1000000:06d}"
    assert await cli(service, "pair", "--approve", wrong) == 1
    refusal = capsys.readouterr()
    assert codes[0] not in refusal.out + refusal.err  # never tells the right one
    assert not pairing.done()
    assert await cli(service, "pair", "--approve", codes[0]) == 0
    await pairing
    assert "Paired." in capsys.readouterr().out and len(service.devices.all()) == 1


async def test_interactive_pairing(
    service: Service, admin: AdminServer, capsys: pytest.CaptureFixture[str], monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr("builtins.input", lambda prompt="": "y")
    task = asyncio.create_task(cli(service, "pair"))
    await until(lambda: service.pairing.is_open)
    device = Client("127.0.0.1", service.port, Credentials(secrets.token_hex(16)))
    await device.connect()
    codes: list[str] = []
    await device.pair(lambda code: codes.append(code) or True)
    assert await task == 0
    assert f"{codes[0][:3]} {codes[0][3:]}" in capsys.readouterr().out


async def test_device_commands(
    service: Service, admin: AdminServer, connect: Connect, capsys: pytest.CaptureFixture[str]
) -> None:
    client = await connect()
    short = client.creds.device_id[:8]
    assert await cli(service, "devices") == 0
    assert "connected" in capsys.readouterr().out
    assert await cli(service, "caps", short, "+input.control", "-agent.use") == 0
    changed = (await client.event("caps"))["caps"]
    assert "input.control" in changed and "agent.use" not in changed
    assert await cli(service, "caps", short, "+everything") == 2
    assert await cli(service, "revoke", short) == 0
    assert await client.wait_closed() == "auth"
    assert await cli(service, "revoke", short) == 1


async def test_configuration_commands(
    service: Service, admin: AdminServer, tmp_path: Path, agent: FakeAgent, capsys: pytest.CaptureFixture[str]
) -> None:
    folder = tmp_path / "My Project"
    folder.mkdir()
    for kind, stored in (("projects", "projects"), ("roots", "file_roots")):
        assert await cli(service, kind, "add", str(folder)) == 0
        assert getattr(service.config.current, stored)[0].id == "my-project"
        assert await cli(service, kind) == 0
        assert await cli(service, kind, "remove", str(folder)) == 0
        assert getattr(service.config.current, stored) == []
    assert await cli(service, "apps", "add", "Notes", "notepad.exe", "--icon", "code") == 0
    assert service.config.current.apps[-1].command == ["notepad.exe"]
    assert await cli(service, "apps", "remove", "notes") == 0
    assert await cli(service, "dry-run", "on") == 0 and service.config.current.dry_run_power
    assert await cli(service, "agents", "off", "claude") == 0 and service.config.current.agents["claude"] is False
    assert await cli(service, "logs") == 0 and await cli(service, "status") == 0
    assert "projects.add" in capsys.readouterr().out


async def test_removing_a_project_stops_its_runs(
    service: Service, admin: AdminServer, agent: FakeAgent, project: str
) -> None:
    async def script(run: object, prompt: str) -> bool:
        await run.cancelled.wait()  # type: ignore[attr-defined]
        return False

    agent.script = script  # type: ignore[assignment]
    run = await service.runs.start("claude", project, "x", None, "d")
    assert await cli(service, "projects", "remove", project) == 0
    await until(lambda: run.state == "cancelled")


async def test_approval_on_the_computer(service: Service, admin: AdminServer, agent: FakeAgent, project: str) -> None:
    async def script(run: object, prompt: str) -> bool:
        return await run.approve("Run", "ls")  # type: ignore[attr-defined]

    agent.script = script  # type: ignore[assignment]
    run = await service.runs.start("claude", project, "x", None, "d")
    await until(lambda: run.approvals)

    def work() -> None:
        with AdminClient(service.config_dir) as a:
            waiting = a.call("status")["approvals"][0]
            assert waiting["detail"] == "ls"
            a.call("run.approve", run=waiting["run"], req=waiting["req"], allow=True)

    await asyncio.to_thread(work)
    await until(lambda: run.state == "done")


async def test_lan_switch_rebinds(
    service: Service, admin: AdminServer, connect: Connect, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Without really binding to the network: the address is recorded instead."""
    from pocketos_companion import discovery
    from pocketos_companion.server import Listener

    hosts: list[str] = []
    original = Listener.start

    async def start(self: Listener, host: str, port: int) -> None:
        hosts.append(host)
        await original(self, "127.0.0.1", port)

    async def no_discovery(describe: object) -> None:
        return None

    monkeypatch.setattr(Listener, "start", start)
    monkeypatch.setattr(discovery, "start", no_discovery)
    client = await connect()
    port = service.port
    assert await cli(service, "lan", "on") == 0 and await cli(service, "lan", "off") == 0
    assert hosts == ["0.0.0.0", "127.0.0.1"] and service.port == port
    assert await client.call("agent.runs") == {"runs": []}  # a local session survives
    await connect()

"""Handshake, pairing and session rules over real TLS connections."""

from __future__ import annotations

import asyncio
import contextlib
import json
import secrets
import ssl
import struct

import pytest
from conftest import Connect, FakePlatform, add_device, until

from pocketos_companion import discovery, wire
from pocketos_companion.capabilities import ALL, default_caps, ordered
from pocketos_companion.errors import LinkError
from pocketos_companion.identity import create_identity
from pocketos_companion.pairing import Pairing
from pocketos_companion.service import Service, Timing
from pocketos_companion.server import Listener
from pocketos_companion.testclient import Bye, CallError, Client, Credentials


def stranger(service: Service) -> Client:
    return Client("127.0.0.1", service.port, Credentials(secrets.token_hex(16)))


async def closes(client: Client) -> str | None:
    """Wait for the companion to hang up; the `bye` code if there was one."""
    with contextlib.suppress(asyncio.IncompleteReadError, ConnectionError, ssl.SSLError):
        try:
            while True:
                await asyncio.wait_for(client.receive("nothing"), 5)
        except Bye as e:
            return e.code
    return None


# -- authentication ---------------------------------------------------------------


async def test_authentication(service: Service, connect: Connect) -> None:
    client = await connect()
    assert client.hello["known"] is True and client.hello["pairing"] is False
    assert client.hello["os"] == "windows" and len(client.hello["pc_id"]) == 32
    assert client.caps == ordered(default_caps()) and client.expires_in == 3600
    assert (await client.call("pc.info"))["os"] == "windows"


async def test_tls_12_like_the_c_client(connect: Connect) -> None:
    client = await connect(tls12=True)
    assert client.writer.get_extra_info("ssl_object").version() == "TLSv1.2"
    assert await client.call("agent.runs") == {"runs": []}


async def test_tls_11_is_refused(service: Service) -> None:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname, context.verify_mode = False, ssl.CERT_NONE
    context.set_ciphers("ALL:@SECLEVEL=0")
    context.minimum_version = ssl.TLSVersion.TLSv1
    context.maximum_version = ssl.TLSVersion.TLSv1_1
    with pytest.raises((ssl.SSLError, ConnectionError)):
        await asyncio.open_connection("127.0.0.1", service.port, ssl=context)


async def test_wrong_secret(service: Service) -> None:
    creds = add_device(service)
    creds.secret = b"x" * 32
    client = Client("127.0.0.1", service.port, creds)
    await client.connect()
    with pytest.raises(Bye) as e:
        await client.authenticate()
    assert e.value.code == "auth"


async def test_unknown_device(service: Service) -> None:
    client = stranger(service)
    client.creds.secret = b"x" * 32
    await client.connect()
    assert client.hello["known"] is False
    with pytest.raises(Bye) as e:
        await client.authenticate()
    assert e.value.code == "auth"


async def test_version_mismatch(service: Service) -> None:
    with pytest.raises(Bye) as e:
        await stranger(service).connect(version=2)
    assert e.value.code == "version"


async def test_lockout_says_locked(service: Service, connect: Connect) -> None:
    good = add_device(service)
    for _ in range(5):
        client = stranger(service)
        client.creds.secret = b"x" * 32
        await client.connect()
        with pytest.raises(Bye) as e:
            await client.authenticate()
        assert e.value.code == "auth"
    # Even the right secret has to wait now.
    with pytest.raises(Bye) as e:
        await connect(creds=good)
    assert e.value.code == "locked"
    assert any(x["event"] == "auth.failed" and x["locked"] for x in service.audit.tail(20))


async def test_device_refuses_another_certificate(service: Service) -> None:
    creds = add_device(service)
    creds.fp = b"\0" * 32
    with pytest.raises(LinkError):
        await Client("127.0.0.1", service.port, creds).connect()


async def test_authentication_cannot_be_replayed(service: Service) -> None:
    creds = add_device(service)
    first = Client("127.0.0.1", service.port, creds)
    await first.connect()
    cnonce = b"c" * 32
    mac = wire.client_mac(creds.secret, creds.device_id, wire.unb64(first.hello["nonce"], 32), cnonce, first.fp)
    message = {"t": "auth", "cnonce": wire.b64(cnonce), "mac": wire.b64(mac)}
    second = Client("127.0.0.1", service.port, creds)
    await second.connect()
    await second.send(message)
    assert await closes(second) == "auth"
    await first.send(message)
    assert (await first.receive("auth_ok"))["caps"]


@pytest.mark.parametrize(
    "message",
    [
        {"t": "req", "id": 1, "seq": 1, "m": "pc.info"},
        {"t": "auth", "cnonce": "AAAA", "mac": "AAAA"},
        {"t": "auth", "cnonce": 5},
        {"t": "pair_confirm"},
    ],
)
async def test_nothing_works_before_authentication(service: Service, message: dict[str, object]) -> None:
    client = stranger(service)
    await client.connect()
    await client.send(message)
    assert await closes(client) is None


async def test_silent_peer_is_dropped(service: Service, timing: Timing) -> None:
    timing.handshake = 0.2
    client = stranger(service)
    await client.connect()
    assert await closes(client) is None


# -- pairing -------------------------------------------------------------------------


async def test_pairing_and_reconnect(service: Service, connect: Connect) -> None:
    service.pairing.open()
    client = stranger(service)
    await client.connect()
    assert client.hello["pairing"] is True
    seen: list[str] = []

    async def compare(code: str) -> bool:
        pending = await until(lambda: service.pairing.pending)
        seen.extend([code, pending.code])
        assert service.pairing.approve(f"{code[:3]} {code[3:]}") is None
        return True

    await client.pair(compare)
    assert seen[0] == seen[1] and len(seen[0]) == 6
    assert not service.pairing.is_open  # one window, one device
    assert client.caps == ordered(default_caps())
    again = await connect(creds=client.creds)
    assert (await again.call("agent.projects")) == {"projects": []}
    stored = (service.config_dir / "devices.json").read_text()
    assert client.creds.secret.hex() not in stored and wire.b64(client.creds.secret) not in stored


async def test_no_secret_until_both_sides_agree(service: Service) -> None:
    service.pairing.open()
    client = stranger(service)
    await client.connect()

    async def compare(code: str) -> bool:
        await until(lambda: service.pairing.pending)
        assert service.pairing.approve(code) is None
        await asyncio.sleep(0.3)
        assert service.devices.all() == []
        return True

    await client.pair(compare)
    assert len(service.devices.all()) == 1

    service.pairing.open()
    other = stranger(service)
    await other.connect()
    task = asyncio.create_task(other.pair(lambda code: True))
    await until(lambda: service.pairing.pending and service.pairing.pending.device_confirmed)
    await asyncio.sleep(0.2)
    assert not task.done() and len(service.devices.all()) == 1
    service.pairing.reject()
    with pytest.raises(Bye) as e:
        await task
    assert e.value.code == "pair_denied"


async def test_pairing_must_be_open(service: Service) -> None:
    client = stranger(service)
    await client.connect()
    with pytest.raises(Bye) as e:
        await client.pair(lambda code: True)
    assert e.value.code == "pair_closed"


async def test_pairing_times_out(service: Service) -> None:
    service.pairing = Pairing(window=0.6)
    service.pairing.open()
    client = stranger(service)
    await client.connect()
    with pytest.raises(Bye) as e:
        await client.pair(lambda code: True)
    assert e.value.code == "pair_timeout"
    assert service.devices.all() == []


async def test_closing_pairing_on_the_computer(service: Service) -> None:
    service.pairing.open()
    client = stranger(service)
    await client.connect()
    task = asyncio.create_task(client.pair(lambda code: True))
    await until(lambda: service.pairing.pending)
    service.pairing.close()
    with pytest.raises(Bye) as e:
        await task
    assert e.value.code == "pair_closed"


async def test_wrong_code_is_not_approved(service: Service) -> None:
    service.pairing.open()
    client = stranger(service)
    await client.connect()
    task = asyncio.create_task(client.pair(lambda code: True))
    pending = await until(lambda: service.pairing.pending)
    wrong = f"{(int(pending.code) + 1) % 1000000:06d}"
    for _ in range(3):
        assert "does not match" in (service.pairing.approve(wrong) or "")
    with pytest.raises(Bye) as e:
        await task
    assert e.value.code == "pair_denied"


async def test_broken_commitment(service: Service) -> None:
    service.pairing.open()
    client = stranger(service)
    await client.connect()
    await client.send({"t": "pair_begin", "commit": wire.b64(b"\0" * 32)})
    await client.receive("pair_nonce")
    await client.send({"t": "pair_reveal", "nd": wire.b64(b"n" * 32)})
    assert await closes(client) == "pair_denied"


async def test_one_pairing_at_a_time_and_few_attempts(service: Service) -> None:
    service.pairing.open()
    first = stranger(service)
    await first.connect()
    task = asyncio.create_task(first.pair(lambda code: True))
    await until(lambda: service.pairing.pending)
    second = stranger(service)
    await second.connect()
    with pytest.raises(Bye) as e:
        await second.pair(lambda code: True)
    assert e.value.code == "pair_closed"
    service.pairing.reject()
    with pytest.raises(Bye):
        await task
    for _ in range(4):
        client = stranger(service)
        await client.connect()
        with pytest.raises(LinkError):
            await client.pair(lambda code: False)
        await until(lambda: not service.pairing._claimed)
    assert service.pairing.is_open
    assert not service.pairing.claim() and not service.pairing.is_open


async def test_machine_in_the_middle_gets_different_codes(service: Service) -> None:
    """A relay with its own certificate can forward everything, but the codes differ."""
    fake = create_identity()

    async def relay(reader: asyncio.StreamReader, writer: asyncio.StreamWriter, address: str) -> None:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname, context.verify_mode = False, ssl.CERT_NONE
        up_reader, up_writer = await asyncio.open_connection("127.0.0.1", service.port, ssl=context)
        real_fp = service.identity.fingerprint
        own_nd = secrets.token_bytes(32)
        device_id = ""

        async def to_device() -> None:
            with contextlib.suppress(asyncio.IncompleteReadError, ConnectionError):
                while True:
                    writer.write(wire.encode_json(await wire.read_json(up_reader)))

        pump = asyncio.create_task(to_device())
        with contextlib.suppress(asyncio.IncompleteReadError, ConnectionError):
            while True:
                m = await wire.read_json(reader)
                if m["t"] == "hello":
                    device_id = m["device_id"]
                # The commitment contains the certificate, so the attacker must
                # replace it, and with it the nonce it stands for.
                elif m["t"] == "pair_begin":
                    m["commit"] = wire.b64(wire.commitment(own_nd, device_id, real_fp))
                elif m["t"] == "pair_reveal":
                    m["nd"] = wire.b64(own_nd)
                up_writer.write(wire.encode_json(m))
        pump.cancel()
        up_writer.close()
        writer.close()

    listener = Listener(relay, fake.ssl_context())
    await listener.start("127.0.0.1", 0)
    try:
        service.pairing.open()
        victim = Client("127.0.0.1", listener.port, Credentials(secrets.token_hex(16)))
        await victim.connect()
        assert victim.fp == fake.fingerprint
        codes: list[str] = []

        async def compare(code: str) -> bool:
            pending = await until(lambda: service.pairing.pending)
            codes.extend([code, pending.code])
            return False

        with pytest.raises(LinkError):
            await victim.pair(compare)
        assert codes[0] != codes[1]
        assert service.devices.all() == []
    finally:
        await listener.stop()
        await listener.wait_connections(1)


# -- sessions ----------------------------------------------------------------------------


@pytest.mark.parametrize("numbers", [[2], [1, 1], [1, 3], [True], ["1"], [None]])
async def test_sequence_must_rise_by_one(connect: Connect, numbers: list[object]) -> None:
    client = await connect()
    for n in numbers:
        await client.send({"t": "req", "id": 5, "seq": n, "m": "agent.runs"})
    assert await client.wait_closed() == "seq"


async def test_session_expires(service: Service, timing: Timing, connect: Connect) -> None:
    timing.session = 1
    client = await connect()
    assert client.expires_in == 1
    assert await client.wait_closed(4) == "expired"


async def test_dead_link_and_keep_alive(timing: Timing, connect: Connect) -> None:
    timing.silence = 1.5  # much longer than a ping interval, for a busy computer
    alive, dead = await connect(), await connect()
    for _ in range(8):
        await alive.send({"t": "ping"})
        await asyncio.sleep(0.3)
    assert dead.closed and not alive.closed


async def test_errors(client: Client) -> None:
    for method, params, code in [
        ("nope", {}, "unknown_method"),
        ("pc.launch", {}, "bad_request"),
        ("pc.launch", {"id": "nope"}, "not_found"),
        ("input.move", {"dx": "1", "dy": 0}, "bad_request"),
        ("pc.volume", {"level": 101}, "bad_request"),
        ("monitor.subscribe", {"interval_ms": 100}, "bad_request"),
        ("pc.screenshot", {"w": 400, "h": 100}, "bad_request"),
        ("input.text", {"text": "x" * 513}, "bad_request"),
        ("input.text", {"text": "a\x1b"}, "bad_request"),
        ("input.key", {"key": "f13"}, "bad_request"),
        ("input.key", {"key": "a", "mods": ["hyper"]}, "bad_request"),
        ("media.art", {"size": 64}, "not_found"),
    ]:
        with pytest.raises(CallError) as e:
            await client.call(method, **params)
        assert e.value.code == code, method


async def test_request_id_zero_and_unknown_fields(client: Client, platform: FakePlatform) -> None:
    await client.post("input.move", 0, dx=3, dy=-1, extra=[1])
    await client.send({"t": "future", "x": 1})
    assert await client.call("agent.runs") == {"runs": []}
    assert ("move", 3, -1) in platform.calls


async def test_malformed_requests(connect: Connect) -> None:
    client = await connect()
    client.seq = 1
    client._waiting[4] = future = asyncio.get_running_loop().create_future()
    await client.send({"t": "req", "id": 4, "seq": 1, "m": ["pc.info"], "p": []})
    with pytest.raises(CallError) as e:
        await future
    assert e.value.code == "unknown_method"
    await client.send({"t": "req", "id": "x", "seq": 2, "m": "pc.info"})
    assert await client.wait_closed() is None


async def test_capability_is_required(service: Service, platform: FakePlatform, connect: Connect) -> None:
    client = await connect()  # defaults
    for method in ("input.move", "pc.power", "pc.clipboard_get", "pc.screenshot", "files.roots", "pc.macros", "agent.approve"):
        with pytest.raises(CallError) as e:
            await client.call(method)
        assert e.value.code == "denied", method
    assert platform.calls == []
    assert any(x["event"] == "call.denied" and x["method"] == "pc.power" for x in service.audit.tail(20))


async def test_capabilities_change_live(service: Service, connect: Connect) -> None:
    client = await connect()
    service.set_caps(client.creds.device_id, {"input.control": True, "monitor.read": False})
    event = await client.event("caps")
    assert "input.control" in event["caps"] and "monitor.read" not in event["caps"]
    await client.call("input.move", dx=1, dy=1)
    with pytest.raises(CallError) as e:
        await client.call("monitor.get")
    assert e.value.code == "denied"


async def test_capability_change_stops_running_streams(service: Service, connect: Connect) -> None:
    client = await connect()
    await client.call("monitor.subscribe", interval_ms=500)
    await client.event("monitor.sample")
    service.set_caps(client.creds.device_id, {"monitor.read": False})
    await client.event("caps")
    while not client.events.empty():
        client.events.get_nowait()
    await asyncio.sleep(0.8)
    assert client.events.empty()


async def test_revocation_closes_the_connection(service: Service, connect: Connect) -> None:
    client = await connect()
    assert service.revoke(client.creds.device_id)
    assert await client.wait_closed() == "auth"
    again = Client("127.0.0.1", service.port, client.creds)
    await again.connect()
    assert again.hello["known"] is False
    with pytest.raises(Bye):
        await again.authenticate()


async def test_new_connection_replaces_the_old_one(service: Service, connect: Connect) -> None:
    old = await connect(set(ALL))
    new = await connect(creds=old.creds)
    await old.wait_closed()
    assert await new.call("agent.runs") == {"runs": []}
    assert service.sessions[old.creds.device_id].outbox is not None


async def test_rate_limit_survives_reconnecting(connect: Connect) -> None:
    client = await connect()
    results = await asyncio.gather(*(client.call("agent.runs") for _ in range(100)), return_exceptions=True)
    codes = {e.code for e in results if isinstance(e, CallError)}
    assert "rate_limited" in codes and any(isinstance(r, dict) for r in results)
    again = await connect(creds=client.creds)
    burst = await asyncio.gather(*(again.call("agent.runs") for _ in range(50)), return_exceptions=True)
    assert any(isinstance(e, CallError) and e.code == "rate_limited" for e in burst)


async def test_slow_device_does_not_grow_memory(service: Service, platform: FakePlatform, connect: Connect) -> None:
    client = await connect(set(ALL))
    client._pump.cancel()  # the device stops reading
    client.writer.transport.pause_reading()  # type: ignore[attr-defined]
    session = service.sessions[client.creds.device_id]

    async def flood() -> None:
        n = 0
        while True:
            n += 1
            client.writer.write(wire.encode_json({"t": "ping"}))
            await client.writer.drain()

    with contextlib.suppress(TimeoutError, ConnectionError):
        await asyncio.wait_for(flood(), 2)
    for _ in range(100):
        session.outbox.latest("monitor.sample", "monitor.read", {})
        session.outbox.notice("agent.use", {})
    assert len(session.outbox._control) <= 64
    assert len(session.outbox._latest) == 1 and len(session.outbox._notices) <= 20


async def test_peers_from_the_internet_are_dropped(monkeypatch: pytest.MonkeyPatch, service: Service) -> None:
    monkeypatch.setattr("pocketos_companion.server.allowed_peer", lambda address: False)
    with pytest.raises((ConnectionError, ssl.SSLError)):
        await asyncio.wait_for(stranger(service).connect(), 5)
    assert any(x["event"] == "link.dropped" for x in service.audit.tail(5))


async def test_garbage_frame_closes(connect: Connect) -> None:
    client = await connect()
    client.writer.write(struct.pack(">I", 0x02 << 24 | 8) + b"\0" * 8)
    await client.writer.drain()
    await client.wait_closed()


async def test_listens_on_loopback_only(service: Service) -> None:
    assert service._listener._socket is not None
    assert service._listener._socket.getsockname()[0] == "127.0.0.1"
    assert service.config.current.lan_enabled is False and service._discovery is None


async def test_discovery_answer(service: Service) -> None:
    transport = await discovery.start(service._describe, "127.0.0.1", 0)
    answers: asyncio.Queue[bytes] = asyncio.Queue()

    class Device(asyncio.DatagramProtocol):
        def datagram_received(self, data: bytes, addr: object) -> None:
            answers.put_nowait(data)

    loop = asyncio.get_running_loop()
    device, _ = await loop.create_datagram_endpoint(Device, remote_addr=transport.get_extra_info("sockname"))
    device.sendto(b"something else")
    device.sendto(b"POCKETOS?1")
    answer = json.loads(await asyncio.wait_for(answers.get(), 3))
    assert answer == {
        "pocketos": 1, "pc_id": service.identity.pc_id, "name": service.pc_name, "os": "windows", "port": service.port,
    }  # fmt: skip
    device.sendto(b"POCKETOS?1")  # too soon
    await asyncio.sleep(0.2)
    assert answers.empty()
    device.close()
    transport.close()

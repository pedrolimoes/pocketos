"""Frames, vectors, text cleaning, limits: everything without a connection."""

from __future__ import annotations

import asyncio
import base64
import hashlib
import hmac
import json
import struct
from pathlib import Path

import pytest

from pocketos_companion import wire
from pocketos_companion.audit import AuditLog
from pocketos_companion.errors import LinkError, RpcError
from pocketos_companion.network import allowed_peer
from pocketos_companion.params import Params
from pocketos_companion.ratelimit import DeviceLimits, Lockout
from pocketos_companion.text import StreamCleaner, clean, clip, cut_json, json_len, visible

VECTORS = Path(__file__).parents[2] / "protocol/vectors/handshake.json"


def feed(data: bytes, *, eof: bool = True) -> asyncio.StreamReader:
    reader = asyncio.StreamReader()
    reader.feed_data(data)
    if eof:
        reader.feed_eof()
    return reader


async def test_frame_round_trip_at_the_limit() -> None:
    text = "x" * (wire.MAX_JSON - len('{"a":""}'))
    frame = wire.encode_json({"a": text})
    assert len(frame) == wire.MAX_JSON + 4
    assert await wire.read_json(feed(frame)) == {"a": text}
    with pytest.raises(ValueError):
        wire.encode_json({"a": text + "x"})


@pytest.mark.parametrize(
    "data",
    [
        struct.pack(">I", 0x01 << 24 | 16385) + b"x" * 16385,
        struct.pack(">I", 0x03 << 24 | 2) + b"{}",
        struct.pack(">I", 0x00 << 24 | 2) + b"{}",
        struct.pack(">I", 0x02 << 24 | 8) + b"\0" * 8,  # binary only flows to the device
        struct.pack(">I", 0x01 << 24 | 1) + b"{",
        struct.pack(">I", 0x01 << 24 | 2) + b"[]",
        struct.pack(">I", 0x01 << 24 | 9) + b'{"a":NaN}',
        struct.pack(">I", 0x01 << 24 | 4) + b"\xff\xfe{}",
        struct.pack(">I", 0x01 << 24 | 16000) + b"[" * 16000,
    ],
)
async def test_bad_frames_are_violations(data: bytes) -> None:
    with pytest.raises(LinkError):
        await wire.read_json(feed(data))


async def test_oversized_frame_is_refused_before_it_is_read() -> None:
    with pytest.raises(LinkError):
        await asyncio.wait_for(wire.read_frame(feed(b"\x01\xff\xff\xff", eof=False)), 1)


async def test_binary_chunk() -> None:
    frame = wire.encode_chunk(7, 4096, b"z" * wire.CHUNK)
    kind, payload = await wire.read_frame(feed(frame), allow_binary=True)
    assert kind == 2 and len(payload) == wire.MAX_BINARY and struct.unpack(">II", payload[:8]) == (7, 4096)
    with pytest.raises(ValueError):
        wire.encode_chunk(1, 0, b"z" * (wire.CHUNK + 1))


def _bytes(v: dict[str, str]) -> bytes:
    raw = bytes.fromhex(v["hex"])
    assert base64.b64decode(v["b64"]) == raw
    return raw


def test_auth_vectors() -> None:
    for v in json.loads(VECTORS.read_text("utf-8"))["auth"]:
        secret, sn, cn, fp = (_bytes(v[k]) for k in ("secret", "snonce", "cnonce", "fp"))
        dev = v["device_id"].encode()
        client = hmac.new(secret, b"pocketos-auth-v1 client" + dev + sn + cn + fp, hashlib.sha256).digest()
        server = hmac.new(secret, b"pocketos-auth-v1 server" + dev + cn + sn + fp, hashlib.sha256).digest()
        assert _bytes(v["client_mac"]) == client == wire.client_mac(secret, v["device_id"], sn, cn, fp)
        assert _bytes(v["server_mac"]) == server == wire.server_mac(secret, v["device_id"], sn, cn, fp)
        assert client != server


def test_pairing_vectors() -> None:
    vectors = json.loads(VECTORS.read_text("utf-8"))["pairing"]
    for v in vectors:
        nd, ns, fp = (_bytes(v[k]) for k in ("nd", "ns", "fp"))
        dev = v["device_id"].encode()
        commit = hashlib.sha256(b"pocketos-pair-v1" + nd + dev + fp).digest()
        digest = hashlib.sha256(b"pocketos-sas-v1" + fp + nd + ns + dev).digest()
        code = str(struct.unpack(">I", digest[:4])[0] % 1000000).zfill(6)
        assert _bytes(v["commit"]) == commit == wire.commitment(nd, v["device_id"], fp)
        assert v["code"] == code == wire.pairing_code(fp, nd, ns, v["device_id"])
    assert any(v["code"].startswith("0") for v in vectors)
    assert vectors[0]["code"] != vectors[1]["code"]  # another certificate, another code


def test_ansi_and_controls_are_removed() -> None:
    assert clean("\x1b[1;31mred\x1b[0m \x1b]0;title\x07ok\x00\x08\r\nnext\ttab") == "red ok\nnext\ttab"
    assert clean("a\u202eb\x9b2Jc") == "abc"


def test_escape_split_between_chunks() -> None:
    cleaner = StreamCleaner()
    assert "".join(cleaner.feed(c) for c in "a\x1b[38;5;12mb\x1b]0;t\x07c") == "abc"


def test_visible_shows_what_is_hidden() -> None:
    assert visible("rm a\u202eb\x1b[8m") == "rm a\\u202eb\\u001b[8m"


def test_clipping_counts_encoded_bytes() -> None:
    s = '"\u00e9\n' * 100
    for limit in (3, 50, 101):
        assert json_len(s[: cut_json(s, limit)]) <= limit
        assert json_len(clip(s, limit)) <= limit
    assert clip("short", 100) == "short"


class Clock:
    now = 1000.0

    def __call__(self) -> float:
        return self.now


def test_rate_limits() -> None:
    clock = Clock()
    limits = DeviceLimits(clock)
    assert [limits.allow("pc.info") for _ in range(61)] == [True] * 60 + [False]
    assert [limits.allow("input.move") for _ in range(241)] == [True] * 240 + [False]
    clock.now += 1
    assert [limits.allow("pc.info") for _ in range(31)] == [True] * 30 + [False]
    clock.now += 60
    prompts = [limits.allow("agent.start" if i % 2 else "assistant.ask") for i in range(13)]
    assert prompts == [True] * 12 + [False]
    assert [limits.allow("pc.power") for _ in range(7)] == [True] * 6 + [False]


def test_lockout_opens_again_after_a_minute() -> None:
    clock = Clock()
    lock = Lockout(clock=clock)
    assert [lock.fail("a") for _ in range(5)] == [False] * 4 + [True]
    assert lock.locked("a") and not lock.locked("b")
    clock.now += 60
    assert not lock.locked("a")
    for _ in range(10):  # slow failures never lock
        clock.now += 16
        assert not lock.fail("a")


@pytest.mark.parametrize(
    ("address", "ok"),
    [
        ("127.0.0.1", True), ("192.168.1.5", True), ("10.0.0.1", True), ("172.16.3.4", True), ("169.254.1.1", True),
        ("::1", True), ("fe80::1%eth0", True), ("::ffff:192.168.1.5", True), ("8.8.8.8", False), ("::ffff:8.8.8.8", False),
        ("2606:4700::1", False), ("100.64.1.1", False), ("172.32.0.1", False), ("0.0.0.0", False), ("224.0.0.1", False),
        ("nonsense", False),
    ],
)  # fmt: skip
def test_only_private_peers(address: str, ok: bool) -> None:
    assert allowed_peer(address) is ok


@pytest.mark.parametrize(
    "check",
    [
        lambda p: p.integer("bool", 0, 5), lambda p: p.integer("float", 0, 5), lambda p: p.integer("big", 0, 5),
        lambda p: p.integer("missing", 0, 5), lambda p: p.number("huge"), lambda p: p.number("text"),
        lambda p: p.boolean("float"), lambda p: p.text("text", 3), lambda p: p.text("blank", 10),
        lambda p: p.text("surrogate", 10), lambda p: p.ident("path"), lambda p: p.ident("newline"),
        lambda p: p.choice("text", ("a",)), lambda p: p.choice("list", ("a",)), lambda p: p.choices("list", ("a",)),
        lambda p: p.choices("text", ("a",)),
    ],
)  # fmt: skip
def test_bad_parameters(check: object) -> None:
    p = Params(
        {
            "bool": True, "float": 1.5, "big": 6, "huge": 10**400, "text": "hello", "blank": "  ", "surrogate": "\ud800",
            "path": "../x", "newline": "abc\n", "list": [["a"]],
        }
    )  # fmt: skip
    with pytest.raises(RpcError) as e:
        check(p)  # type: ignore[operator]
    assert e.value.code == "bad_request"


def test_audit_rotates_and_throttles(tmp_path: Path) -> None:
    log = AuditLog(tmp_path, max_bytes=500, keep=2)
    for i in range(40):
        log.write("event", i=i)
    assert sorted(p.name for p in tmp_path.iterdir()) == ["audit.jsonl", "audit.jsonl.1", "audit.jsonl.2"]
    assert all(p.stat().st_size <= 500 for p in tmp_path.iterdir())
    for _ in range(5):
        log.write("denied", throttle="x")
    assert sum(e["event"] == "denied" for e in log.tail(100)) == 1


def test_master_key_in_a_keyring(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    import keyring
    from keyring.backend import KeyringBackend

    from pocketos_companion.vault import VaultError, open_vault

    kept: dict[tuple[str, str], str] = {}

    class Memory(KeyringBackend):
        priority = 1  # type: ignore[assignment]

        def get_password(self, service: str, username: str) -> str | None:
            return kept.get((service, username))

        def set_password(self, service: str, username: str, password: str) -> None:
            kept[service, username] = password

        def delete_password(self, service: str, username: str) -> None:
            del kept[service, username]

    fake = Memory()
    monkeypatch.setattr(keyring, "get_keyring", lambda: fake)
    monkeypatch.setattr(keyring, "get_password", fake.get_password)
    monkeypatch.setattr(keyring, "set_password", fake.set_password)
    vault = open_vault(tmp_path, "svc")
    assert vault.where == "keyring" and list(kept) == [("svc", "master-key")]
    assert open_vault(tmp_path, "svc").open(vault.seal(b"x", "l"), "l") == b"x"
    assert not list(tmp_path.iterdir())

    # A Mac asks again after an update. A refusal must not leave a new key behind that opens nothing.
    def refused(service: str, username: str) -> str:
        raise RuntimeError("denied")

    monkeypatch.setattr(keyring, "get_password", refused)
    (tmp_path / "identity.json").write_text("{}")
    with pytest.raises(VaultError, match="keyring"):
        open_vault(tmp_path, "svc")
    assert not (tmp_path / "master.key").exists()

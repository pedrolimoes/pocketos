"""Reference client for the link protocol. Used by the tests and from the command line:

    python -m pocketos_companion.testclient --state device.json pair
    python -m pocketos_companion.testclient --state device.json call pc.info
    python -m pocketos_companion.testclient --state device.json call monitor.subscribe '{"interval_ms":1000}' --listen 5

It shares only `wire.py` with the service.
"""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import hashlib
import hmac
import json
import os
import secrets
import ssl
import struct
import sys
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import wire
from .errors import LinkError
from .private_file import write_private


class Bye(Exception):
    """The companion said goodbye."""

    def __init__(self, code: str, msg: str = "") -> None:
        super().__init__(f"{code}: {msg}")
        self.code = code


class CallError(Exception):
    def __init__(self, code: str, msg: str) -> None:
        super().__init__(f"{code}: {msg}")
        self.code = code


@dataclass
class Credentials:
    device_id: str
    fp: bytes = b""
    secret: bytes = b""


@dataclass
class Client:
    host: str
    port: int
    creds: Credentials
    name: str = "PocketOS"
    model: str = "test client"
    tls12: bool = False
    hello: dict[str, Any] = field(default_factory=dict)
    caps: list[str] = field(default_factory=list)
    expires_in: int = 0
    fp: bytes = b""
    seq: int = 0
    events: asyncio.Queue[dict[str, Any]] = field(default_factory=asyncio.Queue)
    transfers: dict[int, bytearray] = field(default_factory=dict)
    bye: str | None = None

    async def connect(self, version: int = wire.VERSION) -> None:
        """TLS and hello. The pinned fingerprint is checked before anything is sent."""
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE  # replaced by the fingerprint
        if self.tls12:
            context.maximum_version = ssl.TLSVersion.TLSv1_2
        self.reader, self.writer = await asyncio.open_connection(self.host, self.port, ssl=context)
        certificate = self.writer.get_extra_info("ssl_object").getpeercert(binary_form=True)
        self.fp = hashlib.sha256(certificate).digest()
        if self.creds.fp and not hmac.compare_digest(self.creds.fp, self.fp):
            await self.close()
            raise LinkError("the companion's certificate has changed")
        await self.send(
            {"t": "hello", "v": version, "device_id": self.creds.device_id, "name": self.name, "model": self.model, "fw": "0.1.0"}
        )
        self.hello = await self.receive("hello")

    async def send(self, message: dict[str, Any]) -> None:
        self.writer.write(wire.encode_json(message))
        await self.writer.drain()

    async def receive(self, kind: str) -> dict[str, Any]:
        while True:
            message = await wire.read_json(self.reader)
            if message.get("t") == "bye":
                raise Bye(message["code"], message.get("msg", ""))
            if message.get("t") == kind:
                return message

    async def authenticate(self) -> None:
        snonce = wire.unb64(self.hello["nonce"], 32)
        cnonce = os.urandom(32)
        mac = wire.client_mac(self.creds.secret, self.creds.device_id, snonce, cnonce, self.fp)
        await self.send({"t": "auth", "cnonce": wire.b64(cnonce), "mac": wire.b64(mac)})
        answer = await self.receive("auth_ok")
        expected = wire.server_mac(self.creds.secret, self.creds.device_id, snonce, cnonce, self.fp)
        if not hmac.compare_digest(wire.unb64(answer["mac"], 32), expected):
            await self.close()
            raise LinkError("the companion could not prove its identity")
        self.caps, self.expires_in = answer["caps"], answer["expires_in"]
        self._waiting: dict[int, asyncio.Future[Any]] = {}
        self._pump = asyncio.create_task(self._read_forever())

    async def pair(self, compare: Callable[[str], Any]) -> None:
        """`compare` shows the code and returns (or resolves to) whether to go on."""
        nd = os.urandom(32)
        commit = wire.commitment(nd, self.creds.device_id, self.fp)
        await self.send({"t": "pair_begin", "commit": wire.b64(commit)})
        ns = wire.unb64((await self.receive("pair_nonce"))["ns"], 32)
        await self.send({"t": "pair_reveal", "nd": wire.b64(nd)})
        agreed = compare(wire.pairing_code(self.fp, nd, ns, self.creds.device_id))
        if asyncio.iscoroutine(agreed):
            agreed = await agreed
        if not agreed:
            await self.close()
            raise LinkError("the codes did not match")
        await self.send({"t": "pair_confirm"})
        answer = await self.receive("pair_ok")
        self.creds.secret, self.creds.fp = wire.unb64(answer["secret"], 32), self.fp
        self.caps = answer["caps"]
        await self.close()

    async def _read_forever(self) -> None:
        expected = 1
        failure: Exception = Bye("", "connection closed")
        try:
            while True:
                kind, payload = await wire.read_frame(self.reader, allow_binary=True)
                if kind == wire.FRAME_BINARY:
                    xfer, offset = struct.unpack(">II", payload[:8])
                    data = self.transfers.setdefault(xfer, bytearray())
                    if offset != len(data):
                        raise LinkError("gap in a transfer")
                    data += payload[8:]
                    continue
                message = wire.decode_json(payload)
                if message["t"] == "bye":
                    self.bye = message["code"]
                    failure = Bye(message["code"], message.get("msg", ""))
                    return
                if message["t"] == "res":
                    future = self._waiting.pop(message["id"], None)
                    if future is not None and not future.done():
                        if message["ok"]:
                            future.set_result(message["r"])
                        else:
                            future.set_exception(CallError(message["e"]["code"], message["e"]["msg"]))
                elif message["t"] == "evt":
                    if message["seq"] != expected:
                        raise LinkError("bad event sequence")
                    expected += 1
                    self.events.put_nowait(message)
        except (asyncio.IncompleteReadError, ConnectionError, ssl.SSLError):
            pass
        except LinkError as e:
            failure = e
        finally:
            for future in self._waiting.values():
                if not future.done():
                    future.set_exception(failure)
            self.closed = True

    closed: bool = False

    async def post(self, method: str, request_id: int = 0, **params: Any) -> None:
        """Send a request without waiting for its answer."""
        self.seq += 1
        await self.send({"t": "req", "id": request_id, "seq": self.seq, "m": method, "p": params})

    async def call(self, method: str, timeout: float = 30, **params: Any) -> Any:
        if self.closed:
            raise Bye(self.bye or "", "connection closed")
        future: asyncio.Future[Any] = asyncio.get_running_loop().create_future()
        self._waiting[self.seq + 1] = future
        await self.post(method, self.seq + 1, **params)
        return await asyncio.wait_for(future, timeout)

    async def event(self, name: str, timeout: float = 5) -> dict[str, Any]:
        """The next event called `name`; others are skipped."""
        async with asyncio.timeout(timeout):
            while True:
                message = await self.events.get()
                if message["n"] == name:
                    return message["p"]

    async def transfer(self, info: dict[str, Any], timeout: float = 10) -> bytes:
        async with asyncio.timeout(timeout):
            while len(self.transfers.get(info["xfer"], b"")) < info["size"]:
                await asyncio.sleep(0.01)
        return bytes(self.transfers.pop(info["xfer"]))

    async def wait_closed(self, timeout: float = 5) -> str | None:
        await asyncio.wait_for(asyncio.shield(self._pump), timeout)
        return self.bye

    async def close(self) -> None:
        pump = getattr(self, "_pump", None)
        if pump is not None:
            pump.cancel()
            await asyncio.gather(pump, return_exceptions=True)
        self.writer.close()
        with contextlib.suppress(OSError, ssl.SSLError):
            await self.writer.wait_closed()


def _load(path: Path) -> Credentials:
    if not path.exists():
        return Credentials(secrets.token_hex(16))
    raw = json.loads(path.read_text("utf-8"))
    return Credentials(raw["device_id"], bytes.fromhex(raw["fp"]), bytes.fromhex(raw["secret"]))


async def _main(args: argparse.Namespace) -> int:
    path = Path(args.state)
    creds = _load(path)
    client = Client(args.host, args.port, creds, model="test client", tls12=args.tls12)
    if args.action == "pair":
        creds.fp = creds.secret = b""
        await client.connect()

        async def compare(code: str) -> bool:
            print(f"Code: {code[:3]} {code[3:]}", flush=True)
            return args.yes or (await asyncio.to_thread(input, "Same code on the computer? [y/N] ")).lower() == "y"

        await client.pair(compare)
        body = {"device_id": creds.device_id, "fp": creds.fp.hex(), "secret": creds.secret.hex()}
        write_private(path, json.dumps(body).encode())
        print("Paired. Allowed:", ", ".join(client.caps))
        return 0
    if not creds.secret:
        print("Not paired yet.", file=sys.stderr)
        return 1
    await client.connect()
    await client.authenticate()
    result = await client.call(args.method, timeout=60, **json.loads(args.params))
    print(json.dumps(result, indent=2, ensure_ascii=False))
    if "xfer" in result:
        print(f"received {len(await client.transfer(result))} bytes")
    with contextlib.suppress(TimeoutError):
        pinged = time.monotonic()
        async with asyncio.timeout(args.listen):
            while args.listen:
                try:
                    event = await asyncio.wait_for(client.events.get(), 10)
                except TimeoutError:
                    event = None
                if time.monotonic() - pinged >= 10:  # the service drops a silent client after 30 s
                    await client.send({"t": "ping"})
                    pinged = time.monotonic()
                if event is not None:
                    print(json.dumps(event, ensure_ascii=False), flush=True)
    await client.close()
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(prog="python -m pocketos_companion.testclient")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=wire.DEFAULT_PORT)
    parser.add_argument("--state", default="pocketos-testclient.json", help="where the pairing is stored")
    parser.add_argument("--tls12", action="store_true", help="use TLS 1.2 like the C client")
    sub = parser.add_subparsers(dest="action", required=True)
    pair = sub.add_parser("pair")
    pair.add_argument("--yes", action="store_true", help="confirm on the device side without asking")
    call = sub.add_parser("call")
    call.add_argument("method")
    call.add_argument("params", nargs="?", default="{}")
    call.add_argument("--listen", type=float, default=0, help="then print events for this many seconds")
    args = parser.parse_args()
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="replace")
    try:
        return asyncio.run(_main(args))
    except (Bye, CallError, LinkError, OSError) as e:
        print(f"Error: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

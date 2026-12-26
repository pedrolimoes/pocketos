"""One connection: handshake, pairing, then requests and events."""

from __future__ import annotations

import asyncio
import contextlib
import hmac
import logging
import os
import re
import secrets
import time
from collections.abc import Callable
from typing import TYPE_CHECKING, Any

from .capabilities import default_caps, ordered
from .control import HeldInput
from .devices import Device
from .errors import LinkError, RpcError
from .outbox import Outbox
from .pairing import PendingPair
from .params import Params
from .router import METHODS, Reply
from .text import one_line
from .wire import (
    VERSION,
    b64,
    client_mac,
    commitment,
    encode_json,
    pairing_code,
    read_json,
    server_mac,
    unb64,
)

if TYPE_CHECKING:
    from .service import Service

log = logging.getLogger(__name__)
_DEVICE_ID = re.compile(r"[0-9a-fA-F]{32}")
MAX_CONCURRENT = 8


class Session:
    def __init__(
        self, service: Service, reader: asyncio.StreamReader, writer: asyncio.StreamWriter, address: str
    ) -> None:
        self.service = service
        self.address = address
        self.device_id = ""
        self.authenticated = False
        self.outbox = Outbox(self.has)
        self.held = HeldInput(service.platform)
        self.monitor_task: asyncio.Task[None] | None = None
        self.media_listener: Callable[[dict[str, Any]], None] | None = None
        self._reader, self._writer = reader, writer
        self._name, self._model = "", ""
        self._snonce = os.urandom(32)
        self._requests: set[asyncio.Task[None]] = set()
        self._main: asyncio.Task[Any] | None = None
        self._bye: str | None = None

    # -- life cycle -----------------------------------------------------------

    async def serve(self) -> None:
        self._main = asyncio.current_task()
        bye: str | None = None
        try:
            hello = await self._handshake_message()
            if await self._greet(hello):
                await self._converse()
        except LinkError as e:
            bye = e.bye
            log.debug("closing %s: %s", self.address, e)
        except (asyncio.IncompleteReadError, ConnectionError, TimeoutError):
            pass
        except asyncio.CancelledError:
            if self._bye is None and not self.service.closing:
                raise
            bye = self._bye
        finally:
            await self._cleanup(bye)

    def end(self, bye: str) -> None:
        """Close from outside; an empty code closes without a farewell."""
        if self._bye is None:
            self._bye = bye
            if self._main is not None:
                self._main.cancel()

    async def _cleanup(self, bye: str | None) -> None:
        self.authenticated = False
        self.held.release()
        if self.monitor_task is not None:
            self.monitor_task.cancel()
        if self.media_listener is not None:
            self.service.media.remove(self.media_listener)
        for task in list(self._requests):
            task.cancel()
        self.outbox.close()
        with contextlib.suppress(ConnectionError, TimeoutError, OSError, RuntimeError):
            if bye:
                await asyncio.wait_for(self._send({"t": "bye", "code": bye, "msg": _FAREWELL.get(bye, "")}), 2)
            self._writer.close()
            await asyncio.wait_for(self._writer.wait_closed(), 2)
        transport = self._writer.transport
        if transport is not None:
            transport.abort()

    async def _send(self, message: dict[str, Any]) -> None:
        self._writer.write(encode_json(message))
        await self._writer.drain()

    # -- before authentication ------------------------------------------------

    async def _handshake_message(self, timeout: float | None = None) -> dict[str, Any]:
        """The next message that is not a keep-alive."""
        async with asyncio.timeout(self.service.timing.handshake if timeout is None else timeout):
            while True:
                message = await read_json(self._reader)
                if message.get("t") == "ping":
                    await self._send({"t": "pong"})
                elif message.get("t") != "pong":
                    return message

    async def _greet(self, hello: dict[str, Any]) -> bool:
        """Answer the hello; True once the device is authenticated."""
        if self.service.lockout.locked(self.address):
            raise LinkError("address is locked out", "locked")
        if hello.get("t") != "hello":
            raise LinkError("expected hello")
        version = hello.get("v")
        if isinstance(version, bool) or version != VERSION:
            raise LinkError("version mismatch", "version")
        device_id = hello.get("device_id")
        if not isinstance(device_id, str) or not _DEVICE_ID.fullmatch(device_id):
            raise LinkError("bad device id")
        self.device_id = device_id
        self._name = one_line(str(hello.get("name") or "PocketOS"), 40)
        self._model = one_line(str(hello.get("model") or ""), 40)
        await self._send(
            {
                "t": "hello",
                "v": VERSION,
                "pc_id": self.service.identity.pc_id,
                "name": self.service.pc_name,
                "os": self.service.platform.name,
                "nonce": b64(self._snonce),
                "known": self.service.devices.get(device_id) is not None,
                "pairing": self.service.pairing.is_open,
            }
        )
        message = await self._handshake_message()
        if message.get("t") == "auth":
            await self._authenticate(message)
            return True
        if message.get("t") == "pair_begin":
            await self._pair(message)
            return False
        raise LinkError("expected auth or pair_begin")

    async def _authenticate(self, message: dict[str, Any]) -> None:
        service = self.service
        cnonce = unb64(message.get("cnonce"), 32)
        mac = unb64(message.get("mac"), 32)
        device = service.devices.get(self.device_id)
        # An unknown device costs the same work as a wrong secret.
        secret = device.secret if device else service.decoy_secret
        fp = service.identity.fingerprint
        valid = hmac.compare_digest(mac, client_mac(secret, self.device_id, self._snonce, cnonce, fp))
        if device is None or not valid:
            locked = service.lockout.fail(self.address)
            service.audit.write(
                "auth.failed", device=self.device_id, address=self.address, known=device is not None, locked=locked
            )
            raise LinkError("authentication failed", "auth")
        service.lockout.succeed(self.address)
        service.register(self)
        self.authenticated = True
        await self._send(
            {
                "t": "auth_ok",
                "mac": b64(server_mac(secret, self.device_id, self._snonce, cnonce, fp)),
                "expires_in": service.timing.session,
                "caps": ordered(device.caps),
            }
        )
        service.devices.touch(self.device_id)
        service.audit.write("auth.ok", device=self.device_id, address=self.address)

    async def _pair(self, message: dict[str, Any]) -> None:
        service, pairing = self.service, self.service.pairing
        commit = unb64(message.get("commit"), 32)
        if not pairing.claim():
            raise LinkError("pairing is not open", "pair_closed")
        try:
            await self._compare_numbers(commit)
        except TimeoutError:
            service.audit.write("pair.timeout", device=self.device_id, address=self.address)
            raise LinkError("pairing timed out", "pair_timeout") from None
        finally:
            pairing.release()

    async def _compare_numbers(self, commit: bytes) -> None:
        service, pairing = self.service, self.service.pairing
        fp = service.identity.fingerprint
        ns = os.urandom(32)
        await self._send({"t": "pair_nonce", "ns": b64(ns)})
        reveal = await self._handshake_message()
        if reveal.get("t") != "pair_reveal":
            raise LinkError("expected pair_reveal")
        nd = unb64(reveal.get("nd"), 32)
        if not hmac.compare_digest(commit, commitment(nd, self.device_id, fp)):
            service.audit.write("pair.bad_commitment", device=self.device_id, address=self.address)
            raise LinkError("the commitment does not match", "pair_denied")
        pending = PendingPair(
            device_id=self.device_id,
            name=self._name,
            model=self._model,
            address=self.address,
            code=pairing_code(fp, nd, ns, self.device_id),
            decision=asyncio.get_running_loop().create_future(),
        )
        pairing.pending = pending
        service.audit.write("pair.requested", device=self.device_id, name=self._name, address=self.address)

        async def device_side() -> None:
            confirm = await self._handshake_message(pairing.remaining)
            if confirm.get("t") != "pair_confirm":
                raise LinkError("expected pair_confirm")
            pending.device_confirmed = True
            # Keep reading, so that a device that gives up is noticed at once.
            await self._handshake_message(pairing.remaining + 1)
            raise LinkError("unexpected message during pairing")

        device = asyncio.create_task(device_side())
        try:
            async with asyncio.timeout(pairing.remaining):
                refused = None
                while not (pending.device_confirmed and pending.decision.done()):
                    done, _ = await asyncio.wait({device}, timeout=0.05)
                    if device in done:
                        device.result()
                    if pending.decision.done():
                        refused = pending.decision.result()
                        if refused is not None:
                            break
            if refused is not None:
                service.audit.write("pair.refused", device=self.device_id, reason=refused)
                raise LinkError("pairing refused", refused)
        finally:
            device.cancel()
            await asyncio.gather(device, return_exceptions=True)
        await self._grant()

    async def _grant(self) -> None:
        service = self.service
        previous = service.devices.get(self.device_id)
        device = Device(
            id=self.device_id,
            name=self._name,
            model=self._model,
            secret=secrets.token_bytes(32),
            caps=default_caps(),
            paired_at=int(time.time()),
        )
        service.devices.put(device)
        try:
            await self._send({"t": "pair_ok", "secret": b64(device.secret), "caps": ordered(device.caps)})
        except (ConnectionError, OSError):
            # The device never learned the secret, so it must not stay valid.
            if previous is None:
                service.devices.remove(self.device_id)
            else:
                service.devices.put(previous)
            raise
        service.close_sessions(self.device_id, "auth")
        service.pairing.close()
        service.audit.write("pair.ok", device=self.device_id, name=self._name, address=self.address)
        with contextlib.suppress(asyncio.IncompleteReadError, ConnectionError, TimeoutError, LinkError):
            await self._handshake_message(5)  # the device disconnects by itself

    # -- after authentication -------------------------------------------------

    def has(self, cap: str) -> bool:
        """Checked against the store every time, so changes apply immediately."""
        device = self.service.devices.get(self.device_id)
        return self.authenticated and device is not None and cap in device.caps

    def caps_changed(self) -> None:
        device = self.service.devices.get(self.device_id)
        if device is None:
            return
        if not self.has("input.control"):
            self.held.release()
        self.outbox.latest("caps", None, {"caps": ordered(device.caps)})

    async def _converse(self) -> None:
        sender = asyncio.create_task(self._send_loop())
        receiver = asyncio.create_task(self._receive_loop())
        tasks = {sender, receiver}
        try:
            done, _ = await asyncio.wait(tasks, timeout=self.service.timing.session, return_when=asyncio.FIRST_COMPLETED)
            if not done:
                raise LinkError("session expired", "expired")
            for task in done:
                task.result()
        finally:
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)

    async def _send_loop(self) -> None:
        while True:
            frame = await self.outbox.next_frame()
            self._writer.write(frame)
            async with asyncio.timeout(self.service.timing.silence):
                await self._writer.drain()

    async def _receive_loop(self) -> None:
        expected = 1
        while True:
            async with asyncio.timeout(self.service.timing.silence):
                message = await read_json(self._reader)
            kind = message.get("t")
            if kind == "ping":
                await self.outbox.control({"t": "pong"})
            elif kind == "req":
                seq = message.get("seq")
                if isinstance(seq, bool) or not isinstance(seq, int) or seq != expected:
                    self.service.audit.write("link.bad_sequence", device=self.device_id)
                    raise LinkError("bad sequence number", "seq")
                expected += 1
                await self._accept(message)

    async def _accept(self, message: dict[str, Any]) -> None:
        request_id = message.get("id")
        if isinstance(request_id, bool) or not isinstance(request_id, int) or not 0 <= request_id < 2**53:
            raise LinkError("bad request id")
        method = message.get("m")
        params = message.get("p")
        try:
            entry = self._authorize(method, params)
        except RpcError as e:
            await self._refuse(request_id, e)
            return
        assert isinstance(method, str)
        arguments = Params(params or {})
        if entry.inline:
            # Input must stay in order, and is quick enough to do right here.
            await self._perform(request_id, method, arguments)
        elif len(self._requests) >= MAX_CONCURRENT:
            await self._refuse(request_id, RpcError("busy", "too many requests at once"))
        else:
            task = asyncio.create_task(self._perform(request_id, method, arguments))
            self._requests.add(task)
            task.add_done_callback(self._requests.discard)

    def _authorize(self, method: Any, params: Any) -> Any:
        known = method if isinstance(method, str) and method in METHODS else ""
        if not self.service.limits_for(self.device_id).allow(known):
            raise RpcError("rate_limited", "too many requests")
        if not known:
            raise RpcError("unknown_method", "unknown method")
        if params is not None and not isinstance(params, dict):
            raise RpcError("bad_request", "p must be an object")
        entry = METHODS[known]
        if entry.cap is not None and not self.has(entry.cap):
            self.service.audit.write(
                "call.denied", throttle=f"{self.device_id}:{known}", device=self.device_id, method=known, cap=entry.cap
            )
            raise RpcError("denied", f"this device is not allowed to use {entry.cap}")
        return entry

    async def _perform(self, request_id: int, method: str, params: Params) -> None:
        try:
            result = await METHODS[method].handler(self, params)
            reply = result if isinstance(result, Reply) else Reply(result)
            message = {"t": "res", "id": request_id, "ok": True, "r": reply.result}
            encode_json(message)
        except RpcError as e:
            await self._refuse(request_id, e)
        except Exception as e:
            log.exception("%s failed", method)
            await self._refuse(request_id, RpcError("internal", f"{method} failed ({type(e).__name__})"))
        else:
            await self.outbox.control(message)
            if reply.after is not None:
                reply.after()

    async def _refuse(self, request_id: int, error: RpcError) -> None:
        body = {"code": error.code, "msg": one_line(error.msg, 300)}
        await self.outbox.control({"t": "res", "id": request_id, "ok": False, "e": body})


_FAREWELL = {
    "version": "This companion speaks protocol version 1",
    "auth": "Authentication failed",
    "locked": "Too many failed attempts. Try again in a minute",
    "seq": "Messages arrived out of order",
    "expired": "The session has ended. Sign in again",
    "pair_closed": "Pairing is not open on the computer",
    "pair_denied": "Pairing was rejected",
    "pair_timeout": "Pairing took too long",
}

"""Answers discovery broadcasts. Only runs while LAN access is on."""

from __future__ import annotations

import asyncio
import json
import logging
import socket
import time
from collections.abc import Callable
from typing import Any

from .network import allowed_peer
from .wire import DISCOVERY_PORT

log = logging.getLogger(__name__)
QUERY = b"POCKETOS?1"
_INTERVAL = 0.5


class Responder(asyncio.DatagramProtocol):
    def __init__(self, describe: Callable[[], dict[str, Any]]) -> None:
        self._describe = describe
        self._answered: dict[str, float] = {}
        self._transport: asyncio.DatagramTransport | None = None

    def connection_made(self, transport: asyncio.BaseTransport) -> None:
        assert isinstance(transport, asyncio.DatagramTransport)
        self._transport = transport

    def datagram_received(self, data: bytes, addr: tuple[Any, ...]) -> None:
        now = time.monotonic()
        if data.strip() != QUERY or not allowed_peer(addr[0]) or self._transport is None:
            return
        if now - self._answered.get(addr[0], 0.0) < _INTERVAL:
            return
        if len(self._answered) > 256:
            self._answered.clear()
        self._answered[addr[0]] = now
        self._transport.sendto(json.dumps(self._describe(), ensure_ascii=False).encode("utf-8", "replace"), addr)

    def error_received(self, exc: Exception) -> None:
        log.debug("discovery: %s", exc)


async def start(
    describe: Callable[[], dict[str, Any]], host: str = "0.0.0.0", port: int = DISCOVERY_PORT
) -> asyncio.DatagramTransport:
    transport, _ = await asyncio.get_running_loop().create_datagram_endpoint(
        lambda: Responder(describe), local_addr=(host, port), family=socket.AF_INET
    )
    return transport

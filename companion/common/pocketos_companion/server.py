"""The TLS listener. Peers are filtered before any of their bytes are read."""

from __future__ import annotations

import asyncio
import contextlib
import logging
import socket
import ssl
from collections.abc import Awaitable, Callable

from .network import allowed_peer

log = logging.getLogger(__name__)
MAX_CONNECTIONS = 24
MAX_PER_ADDRESS = 8
_HANDSHAKE_TIMEOUT = 10

Handler = Callable[[asyncio.StreamReader, asyncio.StreamWriter, str], Awaitable[None]]


class Listener:
    def __init__(
        self, handler: Handler, context: ssl.SSLContext, on_drop: Callable[[str], None] = lambda address: None
    ) -> None:
        self._handler, self._context, self._on_drop = handler, context, on_drop
        self._socket: socket.socket | None = None
        self._accepting: asyncio.Task[None] | None = None
        self._connections: dict[asyncio.Task[None], str] = {}
        self.port = 0

    async def start(self, host: str, port: int) -> None:
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
                # Without it another Windows program could take over the port.
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            else:
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            sock.setblocking(False)
            sock.bind((host, port))
            sock.listen(16)
        except OSError:
            sock.close()
            raise
        self._socket, self.port = sock, sock.getsockname()[1]
        self._accepting = asyncio.create_task(self._accept(sock))

    async def _accept(self, sock: socket.socket) -> None:
        loop = asyncio.get_running_loop()
        while True:
            try:
                conn, peer = await loop.sock_accept(sock)
            except OSError as e:
                log.warning("accept failed: %s", e)
                await asyncio.sleep(0.2)
                continue
            address = peer[0]
            same = sum(1 for a in self._connections.values() if a == address)
            if not allowed_peer(address):
                conn.close()
                self._on_drop(address)
            elif len(self._connections) >= MAX_CONNECTIONS or same >= MAX_PER_ADDRESS:
                conn.close()
            else:
                task = asyncio.create_task(self._serve(conn, address))
                self._connections[task] = address
                task.add_done_callback(lambda t: self._connections.pop(t, None))

    async def _serve(self, conn: socket.socket, address: str) -> None:
        loop = asyncio.get_running_loop()
        conn.setblocking(False)
        with contextlib.suppress(OSError):
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        reader = asyncio.StreamReader(limit=32768)
        protocol = asyncio.StreamReaderProtocol(reader)
        try:
            transport, _ = await loop.connect_accepted_socket(
                lambda: protocol, conn, ssl=self._context,
                ssl_handshake_timeout=_HANDSHAKE_TIMEOUT, ssl_shutdown_timeout=2,
            )  # fmt: skip
        except (OSError, ssl.SSLError, TimeoutError) as e:
            log.debug("TLS handshake with %s failed: %s", address, e)
            conn.close()
            return
        transport.set_write_buffer_limits(high=32768)
        writer = asyncio.StreamWriter(transport, protocol, reader, loop)
        await self._handler(reader, writer, address)

    async def stop(self) -> None:
        """Stop accepting. Open sessions are ended by their owner."""
        if self._accepting is not None:
            self._accepting.cancel()
            await asyncio.gather(self._accepting, return_exceptions=True)
            self._accepting = None
        if self._socket is not None:
            self._socket.close()
            self._socket = None

    async def wait_connections(self, timeout: float) -> None:
        tasks = list(self._connections)
        if tasks:
            _, pending = await asyncio.wait(tasks, timeout=timeout)
            for task in pending:
                task.cancel()
            await asyncio.gather(*pending, return_exceptions=True)

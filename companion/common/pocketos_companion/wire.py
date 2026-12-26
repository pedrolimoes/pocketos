"""Frames and handshake arithmetic, exactly as in protocol/PROTOCOL.md."""

from __future__ import annotations

import asyncio
import base64
import binascii
import hashlib
import hmac
import json
import struct
from typing import Any, NoReturn

from .errors import LinkError

VERSION = 1
FRAME_JSON = 0x01
FRAME_BINARY = 0x02
MAX_JSON = 16384
MAX_BINARY = 4104
CHUNK = MAX_BINARY - 8

DEFAULT_PORT = 47811
DISCOVERY_PORT = 47810


def encode_json(obj: Any) -> bytes:
    payload = json.dumps(obj, ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode("utf-8", "replace")
    if len(payload) > MAX_JSON:
        raise ValueError(f"frame of {len(payload)} bytes exceeds {MAX_JSON}")
    return struct.pack(">I", (FRAME_JSON << 24) | len(payload)) + payload


def encode_chunk(xfer: int, offset: int, data: bytes) -> bytes:
    if len(data) > CHUNK:
        raise ValueError("chunk too large")
    head = struct.pack(">I", (FRAME_BINARY << 24) | (len(data) + 8))
    return head + struct.pack(">II", xfer, offset) + data


def _reject_constant(name: str) -> NoReturn:
    raise ValueError(f"{name} is not JSON")


def decode_json(payload: bytes) -> dict[str, Any]:
    try:
        obj = json.loads(payload.decode("utf-8"), parse_constant=_reject_constant)
    except (ValueError, RecursionError) as e:
        raise LinkError("invalid JSON") from e
    if not isinstance(obj, dict):
        raise LinkError("frame is not a JSON object")
    return obj


async def read_frame(reader: asyncio.StreamReader, *, allow_binary: bool = False) -> tuple[int, bytes]:
    """Read one frame. Raises LinkError on a violation, IncompleteReadError on EOF."""
    (word,) = struct.unpack(">I", await reader.readexactly(4))
    kind, length = word >> 24, word & 0xFFFFFF
    limit = {FRAME_JSON: MAX_JSON, FRAME_BINARY: MAX_BINARY if allow_binary else -1}.get(kind, -1)
    if limit < 0:
        raise LinkError(f"unexpected frame type {kind}")
    if length > limit:
        raise LinkError(f"oversized frame ({length} bytes)")
    return kind, await reader.readexactly(length)


async def read_json(reader: asyncio.StreamReader) -> dict[str, Any]:
    _, payload = await read_frame(reader)
    return decode_json(payload)


def b64(data: bytes) -> str:
    return base64.b64encode(data).decode("ascii")


def unb64(value: Any, size: int) -> bytes:
    if not isinstance(value, str) or len(value) > 128:
        raise LinkError("expected base64")
    try:
        data = base64.b64decode(value, validate=True)
    except (binascii.Error, ValueError) as e:
        raise LinkError("expected base64") from e
    if len(data) != size:
        raise LinkError("wrong length")
    return data


def client_mac(secret: bytes, device_id: str, snonce: bytes, cnonce: bytes, fp: bytes) -> bytes:
    msg = b"pocketos-auth-v1 client" + device_id.encode() + snonce + cnonce + fp
    return hmac.digest(secret, msg, "sha256")


def server_mac(secret: bytes, device_id: str, snonce: bytes, cnonce: bytes, fp: bytes) -> bytes:
    msg = b"pocketos-auth-v1 server" + device_id.encode() + cnonce + snonce + fp
    return hmac.digest(secret, msg, "sha256")


def commitment(nd: bytes, device_id: str, fp: bytes) -> bytes:
    return hashlib.sha256(b"pocketos-pair-v1" + nd + device_id.encode() + fp).digest()


def pairing_code(fp: bytes, nd: bytes, ns: bytes, device_id: str) -> str:
    digest = hashlib.sha256(b"pocketos-sas-v1" + fp + nd + ns + device_id.encode()).digest()
    return f"{int.from_bytes(digest[:4], 'big') % 1_000_000:06d}"

"""Read-only access to approved folders."""

from __future__ import annotations

import os
import stat
from pathlib import Path, PurePosixPath, PureWindowsPath
from typing import Any

from .config import ConfigStore
from .errors import RpcError
from .text import clean, clip, json_len

MAX_ENTRIES = 100
CHUNK = 6144
_DENIED = RpcError("denied", "that path is outside the approved folder")


def confine(root: Path, relative: str) -> Path:
    """Resolve `relative` below `root`, following links, or refuse."""
    relative = relative.replace("\\", "/")
    windows, posix = PureWindowsPath(relative), PurePosixPath(relative)
    # A colon would name a drive or an alternate data stream on Windows.
    if "\0" in relative or posix.is_absolute() or windows.drive or windows.root or (os.name == "nt" and ":" in relative):
        raise _DENIED
    if ".." in posix.parts:
        raise _DENIED
    try:
        base = root.resolve(strict=True)
    except OSError:
        raise RpcError("unavailable", "the approved folder no longer exists") from None
    try:
        target = (base / relative).resolve(strict=True)
    except (OSError, RuntimeError, ValueError):
        # Do not reveal whether something exists behind a link that leaves the root.
        if not (base / relative).parent.resolve().is_relative_to(base):
            raise _DENIED from None
        raise RpcError("not_found", "no such file or folder") from None
    if not target.is_relative_to(base):
        raise _DENIED
    return target


class Files:
    def __init__(self, config: ConfigStore) -> None:
        self._config = config

    def roots(self) -> list[dict[str, str]]:
        return [{"id": r.id, "name": clip(r.name, 80)} for r in self._config.current.file_roots]

    def _root(self, root_id: str) -> Path:
        root = next((r for r in self._config.current.file_roots if r.id == root_id), None)
        if root is None:
            raise RpcError("not_found", "unknown folder")
        return Path(root.path)

    def list(self, root_id: str, relative: str) -> dict[str, Any]:
        root = self._root(root_id)
        folder = confine(root, relative)
        if not folder.is_dir():
            raise RpcError("bad_request", "not a folder")
        base = root.resolve()
        entries: list[dict[str, Any]] = []
        try:
            with os.scandir(folder) as found:
                names = sorted(found, key=lambda e: (not e.is_dir(), e.name.casefold()))
        except PermissionError:
            raise RpcError("unavailable", "the computer denied access to that folder") from None
        truncated = False
        budget = 14000
        for entry in names:
            try:
                info = entry.stat()
                linked = entry.is_symlink() or entry.is_junction()
                if linked and not Path(entry.path).resolve(strict=True).is_relative_to(base):
                    continue  # it could not be opened anyway
            except (OSError, RuntimeError):
                continue
            size = json_len(entry.name) + 80
            if len(entries) == MAX_ENTRIES or size > budget:
                truncated = True
                break
            budget -= size
            is_dir = stat.S_ISDIR(info.st_mode)
            entries.append(
                {"name": entry.name, "dir": is_dir, "size": 0 if is_dir else info.st_size, "mtime": int(info.st_mtime)}
            )
        return {"entries": entries, "truncated": truncated}

    def read(self, root_id: str, relative: str, offset: int) -> dict[str, Any]:
        root = self._root(root_id)
        path = confine(root, relative)
        if not path.is_file():
            raise RpcError("bad_request", "not a file")
        try:
            with path.open("rb") as f:
                # The path may have been swapped for a link since it was checked.
                if not os.path.samestat(os.fstat(f.fileno()), os.stat(confine(root, relative))):
                    raise _DENIED
                size = os.fstat(f.fileno()).st_size
                f.seek(offset)
                raw = f.read(CHUNK + 4)
        except PermissionError:
            raise RpcError("unavailable", "the computer denied access to that file") from None
        chunk = raw[:CHUNK]
        text = _decode(chunk, more=len(raw) > CHUNK)
        used = len(text.encode("utf-8"))
        end = offset + used
        # Control characters take six bytes each in JSON and mean nothing on screen.
        return {"text": clean(text), "size": size, "next": end if used and end < size else None}


def _decode(chunk: bytes, *, more: bool) -> str:
    if b"\0" in chunk:
        raise RpcError("unsupported", "not a text file")
    try:
        return chunk.decode("utf-8")
    except UnicodeDecodeError as e:
        # A character cut in half at the end belongs to the next chunk.
        if more and e.start >= len(chunk) - 3 and e.reason == "unexpected end of data":
            return chunk[: e.start].decode("utf-8")
        raise RpcError("unsupported", "not a UTF-8 text file") from None

"""Blocking client for the admin channel, used by the command line and the window."""

from __future__ import annotations

import json
import socket
from pathlib import Path
from typing import Any

from .admin import FILE


class NotRunning(Exception):
    pass


class AdminFailure(Exception):
    pass


class AdminClient:
    def __init__(self, config_dir: Path, timeout: float = 40) -> None:
        try:
            info = json.loads((config_dir / FILE).read_text("utf-8"))
            self._socket = socket.create_connection(("127.0.0.1", info["port"]), timeout=3)
        except (OSError, ValueError, KeyError) as e:
            raise NotRunning("the companion service is not running") from e
        self._socket.settimeout(timeout)
        self._file = self._socket.makefile("rwb")
        self._file.write(json.dumps({"token": info["token"]}).encode() + b"\n")

    def call(self, command: str, /, **params: Any) -> Any:
        try:
            self._file.write(json.dumps({"cmd": command, "p": params}).encode() + b"\n")
            self._file.flush()
            line = self._file.readline()
        except OSError as e:
            raise NotRunning("lost the connection to the companion service") from e
        if not line:
            raise NotRunning("the companion service closed the connection")
        answer = json.loads(line)
        if not answer["ok"]:
            raise AdminFailure(answer["error"])
        return answer.get("r")

    def close(self) -> None:
        self._file.close()
        self._socket.close()

    def __enter__(self) -> AdminClient:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

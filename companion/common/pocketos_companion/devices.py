"""Paired devices. Secrets are sealed with the vault; capabilities are plain."""

from __future__ import annotations

import base64
import json
import logging
import time
from dataclasses import dataclass, field
from pathlib import Path

from .capabilities import ALL, ordered
from .private_file import write_private
from .vault import Vault, VaultError

log = logging.getLogger(__name__)
FILE = "devices.json"


@dataclass
class Device:
    id: str
    name: str
    model: str
    secret: bytes = field(repr=False)
    caps: set[str]
    paired_at: int
    last_seen: int | None = None


class DeviceStore:
    """The single source of truth that every request is checked against."""

    def __init__(self, config_dir: Path, vault: Vault) -> None:
        self._path = config_dir / FILE
        self._vault = vault
        self._devices: dict[str, Device] = {}
        if self._path.exists():
            self._load()

    def _load(self) -> None:
        for raw in json.loads(self._path.read_text("utf-8")):
            try:
                secret = self._vault.open(base64.b64decode(raw["secret"]), f"device:{raw['id']}")
            except VaultError:
                log.error("dropping device %s: its secret cannot be decrypted", raw["id"][:8])
                continue
            self._devices[raw["id"]] = Device(
                id=raw["id"],
                name=raw["name"],
                model=raw.get("model", ""),
                secret=secret,
                caps=set(raw["caps"]) & set(ALL),
                paired_at=raw["paired_at"],
                last_seen=raw.get("last_seen"),
            )

    def _save(self) -> None:
        body = [
            {
                "id": d.id,
                "name": d.name,
                "model": d.model,
                "secret": base64.b64encode(self._vault.seal(d.secret, f"device:{d.id}")).decode(),
                "caps": ordered(d.caps),
                "paired_at": d.paired_at,
                "last_seen": d.last_seen,
            }
            for d in self._devices.values()
        ]
        write_private(self._path, json.dumps(body, indent=2).encode())

    def get(self, device_id: str) -> Device | None:
        return self._devices.get(device_id)

    def all(self) -> list[Device]:
        return list(self._devices.values())

    def put(self, device: Device) -> None:
        device.last_seen = device.last_seen or device.paired_at
        self._devices[device.id] = device
        self._save()

    def remove(self, device_id: str) -> bool:
        if self._devices.pop(device_id, None) is None:
            return False
        self._save()
        return True

    def set_caps(self, device_id: str, changes: dict[str, bool]) -> Device | None:
        device = self._devices.get(device_id)
        if device is None:
            return None
        on = {c for c, v in changes.items() if v}
        off = {c for c, v in changes.items() if not v}
        device.caps = ((device.caps | on) - off) & set(ALL)
        self._save()
        return device

    def touch(self, device_id: str) -> None:
        device = self._devices.get(device_id)
        if device is not None:
            device.last_seen = int(time.time())
            self._save()

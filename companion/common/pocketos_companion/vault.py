"""Encryption at rest: AES-GCM with a master key held by the OS keyring."""

from __future__ import annotations

import base64
import logging
import os
from pathlib import Path

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .private_file import write_private

SEALED = "identity.json"  # the first file that is encrypted with the key
log = logging.getLogger(__name__)
_USER = "master-key"
KEY_FILE = "master.key"


class VaultError(Exception):
    pass


class Vault:
    def __init__(self, key: bytes, where: str) -> None:
        self._aes = AESGCM(key)
        self.where = where

    def seal(self, data: bytes, label: str) -> bytes:
        nonce = os.urandom(12)
        return nonce + self._aes.encrypt(nonce, data, label.encode())

    def open(self, blob: bytes, label: str) -> bytes:
        try:
            return self._aes.decrypt(blob[:12], blob[12:], label.encode())
        except (InvalidTag, ValueError) as e:
            raise VaultError(f"cannot decrypt {label}: wrong master key or damaged file") from e


def _from_keyring(service: str) -> bytes | None:
    """Fetch or create the key. None when there is no usable keyring."""
    try:
        import keyring
        from keyring.backends import fail

        if isinstance(keyring.get_keyring(), fail.Keyring):
            return None
        stored = keyring.get_password(service, _USER)
        if stored is None:
            stored = base64.b64encode(os.urandom(32)).decode()
            keyring.set_password(service, _USER, stored)
            if keyring.get_password(service, _USER) != stored:
                return None
        key = base64.b64decode(stored)
        return key if len(key) == 32 else None
    except Exception as e:  # keyring backends raise their own unrelated types
        log.warning("OS keyring unavailable: %s", type(e).__name__)
        return None


def open_vault(config_dir: Path, service: str | None) -> Vault:
    path = config_dir / KEY_FILE
    if path.exists():
        key = path.read_bytes()
        if len(key) != 32:
            raise VaultError(f"{path} is damaged")
        log.warning("using the master key file %s instead of the OS keyring", path)
        return Vault(key, "file")
    if service is not None:
        key_or_none = _from_keyring(service)
        if key_or_none is not None:
            return Vault(key_or_none, "keyring")
        if (config_dir / SEALED).exists():
            # A new key could not open it, and its file would be preferred from then on.
            raise VaultError("the system's keyring did not give the key; allow it, then start the service again")
    key = os.urandom(32)
    write_private(path, key)
    log.warning("no OS keyring in use: the master key is stored in %s, readable only by you", path)
    return Vault(key, "file")

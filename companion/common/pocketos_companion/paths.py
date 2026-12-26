"""Where the companion keeps its state."""

from __future__ import annotations

import hashlib
import os
import sys
from pathlib import Path

ENV_DIR = "POCKETOS_CONFIG_DIR"
ENV_KEYRING = "POCKETOS_KEYRING_SERVICE"
KEYRING_SERVICE = "PocketOS Companion"


def default_config_dir() -> Path:
    if sys.platform == "win32":
        return Path(os.environ.get("APPDATA") or Path.home() / "AppData/Roaming") / "PocketOS"
    if sys.platform == "darwin":
        return Path.home() / "Library/Application Support/PocketOS"
    return Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config") / "pocketos"


def resolve_config_dir(override: str | None = None) -> Path:
    chosen = override or os.environ.get(ENV_DIR)
    return Path(chosen).expanduser().absolute() if chosen else default_config_dir()


def keyring_service(config_dir: Path) -> str | None:
    """Keyring entry for this directory; None means "use a key file".

    A second configuration directory gets its own entry, so that a test or a
    portable setup can never overwrite the master key of the main one.
    """
    env = os.environ.get(ENV_KEYRING)
    if env is not None:
        return None if env.lower() in ("", "off", "none") else env
    if config_dir == default_config_dir():
        return KEYRING_SERVICE
    digest = hashlib.sha256(str(config_dir).lower().encode()).hexdigest()[:12]
    return f"{KEYRING_SERVICE} ({digest})"

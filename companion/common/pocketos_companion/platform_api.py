"""What the services need from an operating system.

Every method has a default that reports `unsupported`, so a platform module only
implements what it really can do and nothing is silently faked.
"""

from __future__ import annotations

import os
import sys
from collections.abc import Sequence
from dataclasses import dataclass, field
from typing import TYPE_CHECKING, Any, NoReturn

from .errors import RpcError

if TYPE_CHECKING:
    from PIL.Image import Image

    from .config import App

FORBID_POWER_ENV = "POCKETOS_FORBID_POWER"
BUTTONS = ("left", "right", "middle")
NAMED_KEYS = (
    "enter", "esc", "tab", "space", "backspace", "delete", "insert", "up", "down", "left", "right",
    "home", "end", "pageup", "pagedown", *(f"f{i}" for i in range(1, 13)),
)  # fmt: skip


@dataclass
class Window:
    id: str
    title: str
    app: str
    active: bool


@dataclass
class MediaState:
    available: bool = False
    title: str | None = None
    artist: str | None = None
    album: str | None = None
    app: str | None = None
    playing: bool = False
    position: float | None = None
    duration: float | None = None
    art_id: str | None = None
    can: dict[str, bool] = field(default_factory=dict)


@dataclass
class Gpu:
    name: str | None = None
    load: float | None = None
    temp: float | None = None
    reasons: dict[str, str] = field(default_factory=dict)


def _no(what: str) -> NoReturn:
    raise RpcError("unsupported", f"{what} is not supported on this computer")


def guard_power() -> None:
    """Tests set the variable; no code path to a real power action may skip this."""
    if os.environ.get(FORBID_POWER_ENV):
        raise RuntimeError("real power actions are forbidden in this process")


class Platform:
    name = "linux"

    def os_version(self) -> str:
        import platform

        return platform.platform(terse=True)

    def cpu_name(self) -> str | None:
        return None

    def features(self) -> dict[str, bool]:
        """Which optional features work here, checked without side effects."""
        return dict.fromkeys(("volume", "media", "input", "windows", "clipboard", "screenshot", "power"), False)

    def gpu(self) -> Gpu:
        return Gpu(reasons={"gpu": "no supported GPU interface", "gpu_temp": "no supported GPU interface"})

    def cpu_temp(self) -> tuple[float | None, str | None]:
        return None, "not available on this system"

    # Input. Called on the event loop thread, in order, and must not block.
    def move(self, dx: int, dy: int) -> None:
        _no("mouse control")

    def button(self, button: str, down: bool) -> None:
        _no("mouse control")

    def scroll(self, dy: float, dx: float) -> None:
        _no("mouse control")

    def type_text(self, text: str) -> None:
        _no("keyboard control")

    def press_key(self, key: str, mods: Sequence[str]) -> None:
        _no("keyboard control")

    # Everything below runs in a worker thread.
    def volume(self, level: int | None, muted: bool | None) -> tuple[int, bool]:
        _no("volume control")

    def windows(self) -> list[Window]:
        _no("the window list")

    def focus(self, window_id: str) -> None:
        _no("window switching")

    def power(self, action: str) -> None:
        _no("power control")

    def clipboard_get(self) -> str:
        _no("clipboard access")

    def clipboard_set(self, text: str) -> None:
        _no("clipboard access")

    def screenshot(self) -> Image:
        _no("screen capture")

    def launch(self, app: App) -> None:
        _no("launching apps")

    def detect_apps(self) -> list[App]:
        return []

    # Coroutines.
    async def media_state(self) -> MediaState:
        _no("media control")

    async def media_command(self, cmd: str) -> None:
        _no("media control")

    async def media_art(self, art_id: str) -> bytes | None:
        _no("media control")


def current_platform() -> Platform:
    if sys.platform == "win32":
        from pocketos_companion_windows import WindowsPlatform

        return WindowsPlatform()
    if sys.platform == "darwin":
        from pocketos_companion_macos import MacPlatform

        return MacPlatform()
    return Platform()


def public(state: Any) -> dict[str, Any]:
    from dataclasses import asdict

    return asdict(state)

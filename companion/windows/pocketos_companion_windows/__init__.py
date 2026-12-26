"""Windows implementation of the companion's platform interface."""

from __future__ import annotations

import platform
import winreg
from collections.abc import Sequence
from typing import TYPE_CHECKING

from pocketos_companion.config import App
from pocketos_companion.nvidia import Nvidia
from pocketos_companion.platform_api import Gpu, MediaState, Platform, Window

from . import user_input

if TYPE_CHECKING:
    from PIL.Image import Image


class WindowsPlatform(Platform):
    name = "windows"

    def __init__(self) -> None:
        from .media import Media

        self._nvidia = Nvidia()
        self._media = Media()
        self._wheel = user_input.Wheel()

    def os_version(self) -> str:
        release, version, *_ = platform.win32_ver()
        return f"Windows {release} ({version})"

    def cpu_name(self) -> str | None:
        try:
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as k:
                return str(winreg.QueryValueEx(k, "ProcessorNameString")[0]).strip()
        except OSError:
            return None

    def features(self) -> dict[str, bool]:
        return dict.fromkeys(("volume", "media", "input", "windows", "clipboard", "screenshot", "power"), True)

    def gpu(self) -> Gpu:
        return self._nvidia.read()

    def cpu_temp(self) -> tuple[float | None, str | None]:
        # The ACPI thermal zone needs administrator rights and usually is not
        # the CPU sensor; real sensors need a kernel driver. Neither is offered.
        return None, "Windows only gives CPU temperature to administrators or drivers"

    def move(self, dx: int, dy: int) -> None:
        user_input.send(user_input.move_events(dx, dy))

    def button(self, button: str, down: bool) -> None:
        user_input.send(user_input.button_events(button, down))

    def scroll(self, dy: float, dx: float) -> None:
        user_input.send(self._wheel.events(dy, dx))

    def type_text(self, text: str) -> None:
        user_input.send(user_input.text_events(text))

    def press_key(self, key: str, mods: Sequence[str]) -> None:
        user_input.send(user_input.key_events(key, mods))

    def volume(self, level: int | None, muted: bool | None) -> tuple[int, bool]:
        from . import audio

        return audio.volume(level, muted)

    def windows(self) -> list[Window]:
        from . import desktop

        return desktop.windows()

    def focus(self, window_id: str) -> None:
        from . import desktop

        desktop.focus(window_id)

    def power(self, action: str) -> None:
        from . import desktop

        desktop.power(action)

    def clipboard_get(self) -> str:
        from . import desktop

        return desktop.clipboard_get()

    def clipboard_set(self, text: str) -> None:
        from . import desktop

        desktop.clipboard_set(text)

    def screenshot(self) -> Image:
        from PIL import ImageGrab

        return ImageGrab.grab()

    def launch(self, app: App) -> None:
        from . import programs

        programs.launch(app)

    def detect_apps(self) -> list[App]:
        from . import programs

        return programs.detect()

    async def media_state(self) -> MediaState:
        return await self._media.state()

    async def media_command(self, cmd: str) -> None:
        await self._media.command(cmd)

    async def media_art(self, art_id: str) -> bytes | None:
        return self._media.art(art_id)

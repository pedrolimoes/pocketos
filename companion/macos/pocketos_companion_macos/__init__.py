"""macOS implementation of the companion's platform interface.

IMPLEMENTED BUT NEVER RUN ON A MAC. Only what needs no macOS has been tested, on
Windows. Everything that depends on a permission or an optional package reports
itself as unavailable when that is missing.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import time
from collections.abc import Sequence
from pathlib import Path
from typing import TYPE_CHECKING, Any

from pocketos_companion.config import App
from pocketos_companion.errors import RpcError
from pocketos_companion.platform_api import Gpu, MediaState, Platform, Window, guard_power

if TYPE_CHECKING:
    from PIL.Image import Image

try:
    import Quartz
except ImportError:
    Quartz = None

_PERMISSION = "allow the companion under Privacy & Security > "

# Virtual key codes of the ANSI layout (HIToolbox/Events.h).
KEYS = {
    "enter": 36, "esc": 53, "tab": 48, "space": 49, "backspace": 51, "delete": 117, "insert": 114, "up": 126,
    "down": 125, "left": 123, "right": 124, "home": 115, "end": 119, "pageup": 116, "pagedown": 121,
    "f1": 122, "f2": 120, "f3": 99, "f4": 118, "f5": 96, "f6": 97, "f7": 98, "f8": 100, "f9": 101, "f10": 109,
    "f11": 103, "f12": 111,
}  # fmt: skip
LETTERS = {
    "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9, "b": 11, "q": 12, "w": 13,
    "e": 14, "r": 15, "y": 16, "t": 17, "1": 18, "2": 19, "3": 20, "4": 21, "6": 22, "5": 23, "=": 24, "9": 25,
    "7": 26, "-": 27, "8": 28, "0": 29, "]": 30, "o": 31, "u": 32, "[": 33, "i": 34, "p": 35, "l": 37, "j": 38,
    "'": 39, "k": 40, ";": 41, "\\": 42, ",": 43, "/": 44, "n": 45, "m": 46, ".": 47, "`": 50,
}  # fmt: skip
MODS = {"shift": 1 << 17, "ctrl": 1 << 18, "alt": 1 << 19, "meta": 1 << 20}
PLAYERS = ("Spotify", "Music")
DOUBLE_CLICK = 0.5  # seconds, the system's default


def key_code(key: str) -> tuple[int, bool] | None:
    """Virtual key and whether shift is part of the character."""
    if key in KEYS:
        return KEYS[key], False
    if key.lower() in LETTERS:
        return LETTERS[key.lower()], key != key.lower()
    return None


def parse_ioreg(output: str) -> float | None:
    """GPU load from `ioreg -r -d 1 -c IOAccelerator`."""
    found = re.findall(r'"Device Utilization %"\s*=\s*(\d+)', output)
    return float(max(map(int, found))) if found else None


def parse_volume(output: str) -> tuple[int, bool]:
    """`output volume:44, input volume:50, alert volume:100, output muted:false`"""
    level = re.search(r"output volume:(\d+)", output)
    if level is None:  # "missing value" for displays and interfaces without a mixer
        raise RpcError("unavailable", "this audio output has no volume control")
    return int(level[1]), "output muted:true" in output


def _run(*command: str, stdin: str | None = None, timeout: float = 10) -> str:
    # An app has no language in its environment, and pbcopy and pbpaste would then lose accents.
    env = os.environ | {"LC_ALL": "en_US.UTF-8"}
    try:
        done = subprocess.run(
            command, input=stdin, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout,
            check=False, env=env,
        )  # fmt: skip
    except (OSError, subprocess.TimeoutExpired) as e:
        raise RpcError("unavailable", f"{Path(command[0]).name} did not respond") from e
    if done.returncode != 0:
        denied = "-1743" in done.stderr or "not allowed" in done.stderr
        raise RpcError("unavailable", _PERMISSION + "Automation" if denied else f"{Path(command[0]).name} failed")
    return done.stdout.rstrip("\n")


def _script(source: str, *args: str) -> str:
    """Run AppleScript. Values travel as arguments, never inside the source."""
    return _run("osascript", "-", *args, stdin=source)


class MacPlatform(Platform):
    name = "macos"

    def __init__(self) -> None:
        self._wheel = [0.0, 0.0]
        self._down: set[str] = set()
        self._clicks = (0, "", 0.0, (0.0, 0.0))  # how many, with which button, when and where
        self._gpu_name: str | None = None

    def os_version(self) -> str:
        import platform

        return f"macOS {platform.mac_ver()[0]}"

    def cpu_name(self) -> str | None:
        try:
            return _run("sysctl", "-n", "machdep.cpu.brand_string") or None
        except RpcError:
            return None

    def _may_control(self) -> bool:
        return Quartz is not None and bool(Quartz.CGPreflightPostEventAccess())

    def _may_capture(self) -> bool:
        return Quartz is not None and bool(Quartz.CGPreflightScreenCaptureAccess())

    def features(self) -> dict[str, bool]:
        return {
            "volume": True,
            "media": any(self._installed(p) for p in PLAYERS),
            "input": self._may_control(),
            "windows": True,
            "clipboard": True,
            "screenshot": self._may_capture(),
            "power": True,
        }

    # -- metrics ------------------------------------------------------------------

    def gpu(self) -> Gpu:
        reasons = {"gpu_temp": "macOS does not offer GPU temperature to programs"}
        try:
            load = parse_ioreg(_run("ioreg", "-r", "-d", "1", "-c", "IOAccelerator"))
        except RpcError:
            load = None
        if load is None:
            reasons["gpu"] = "the GPU driver does not report its load"
        # On Apple silicon the GPU is part of the chip.
        self._gpu_name = self._gpu_name or self.cpu_name()
        return Gpu(name=self._gpu_name, load=load, reasons=reasons)

    def cpu_temp(self) -> tuple[float | None, str | None]:
        return None, "macOS does not offer CPU temperature to programs"

    # -- input --------------------------------------------------------------------

    def _need_control(self) -> Any:
        if Quartz is None:
            raise RpcError("unsupported", "input needs the pyobjc-framework-Quartz package")
        if not self._may_control():
            raise RpcError("unavailable", _PERMISSION + "Accessibility")
        return Quartz

    @staticmethod
    def _post(event: Any) -> None:
        Quartz.CGEventPost(Quartz.kCGHIDEventTap, event)

    def _mouse(self, kind: int, point: Any, button: int, clicks: int = 0) -> None:
        event = Quartz.CGEventCreateMouseEvent(None, kind, point, button)
        if clicks:
            Quartz.CGEventSetIntegerValueField(event, Quartz.kCGMouseEventClickState, clicks)
        self._post(event)

    def move(self, dx: int, dy: int) -> None:
        q = self._need_control()
        at = q.CGEventGetLocation(q.CGEventCreate(None))
        kind, number = q.kCGEventMouseMoved, q.kCGMouseButtonLeft
        if "left" in self._down:
            kind = q.kCGEventLeftMouseDragged
        elif "right" in self._down:
            kind, number = q.kCGEventRightMouseDragged, q.kCGMouseButtonRight
        self._mouse(kind, (at.x + dx, at.y + dy), number)

    def button(self, button: str, down: bool) -> None:
        q = self._need_control()
        kinds = {
            "left": (q.kCGEventLeftMouseDown, q.kCGEventLeftMouseUp, q.kCGMouseButtonLeft),
            "right": (q.kCGEventRightMouseDown, q.kCGEventRightMouseUp, q.kCGMouseButtonRight),
            "middle": (q.kCGEventOtherMouseDown, q.kCGEventOtherMouseUp, q.kCGMouseButtonCenter),
        }
        press, release, number = kinds[button]
        at = q.CGEventGetLocation(q.CGEventCreate(None))
        if down:
            # Apps do not count clicks themselves: a double click has to say that it is one.
            count, last, when, (x, y) = self._clicks
            now = time.monotonic()
            again = last == button and now - when < DOUBLE_CLICK and abs(at.x - x) < 5 and abs(at.y - y) < 5
            self._clicks = (count + 1 if again else 1, button, now, (at.x, at.y))
        self._mouse(press if down else release, at, number, self._clicks[0])
        (self._down.add if down else self._down.discard)(button)

    def scroll(self, dy: float, dx: float) -> None:
        q = self._need_control()
        steps = []
        for axis, amount in enumerate((dy, dx)):
            self._wheel[axis] += amount * 3  # lines per notch
            whole = int(self._wheel[axis])
            self._wheel[axis] -= whole
            steps.append(whole)
        if any(steps):
            self._post(q.CGEventCreateScrollWheelEvent(None, q.kCGScrollEventUnitLine, 2, *steps))

    def type_text(self, text: str) -> None:
        q = self._need_control()
        for ch in text.replace("\r\n", "\n"):
            if ch in "\n\r\t":
                self.press_key("tab" if ch == "\t" else "enter", ())
                continue
            for down in (True, False):
                event = q.CGEventCreateKeyboardEvent(None, 0, down)
                q.CGEventSetFlags(event, 0)
                q.CGEventKeyboardSetUnicodeString(event, len(ch.encode("utf-16-le")) // 2, ch)
                self._post(event)

    def press_key(self, key: str, mods: Sequence[str]) -> None:
        q = self._need_control()
        found = key_code(key)
        if found is None:
            if mods:
                raise RpcError("unsupported", f"no key for {key!r}")
            self.type_text(key)
            return
        code, shifted = found
        flags = sum(MODS[m] for m in set(mods) | ({"shift"} if shifted else set()))
        for down in (True, False):
            event = q.CGEventCreateKeyboardEvent(None, code, down)
            q.CGEventSetFlags(event, flags)
            self._post(event)

    # -- system ---------------------------------------------------------------------

    def volume(self, level: int | None, muted: bool | None) -> tuple[int, bool]:
        if level is not None:
            _script("on run argv\nset volume output volume (item 1 of argv as integer)\nend run", str(level))
        if muted is not None:
            _script(f"set volume output muted {'true' if muted else 'false'}")
        return parse_volume(_script("get volume settings"))

    def windows(self) -> list[Window]:
        """One entry per app: window titles need more permissions than they are worth."""
        source = """
        set out to ""
        tell application "System Events"
          repeat with p in (every process whose background only is false)
            set out to out & (unix id of p) & tab & (name of p) & tab & (frontmost of p) & linefeed
          end repeat
        end tell
        return out"""
        rows = [line.split("\t") for line in _script(source).splitlines() if line.count("\t") == 2]
        return [Window(pid, name, name, front == "true") for pid, name, front in rows]

    def focus(self, window_id: str) -> None:
        if window_id not in {w.id for w in self.windows()}:
            raise RpcError("not_found", "no such window")
        _script(
            'on run argv\ntell application "System Events" to set frontmost of '
            "(first process whose unix id is (item 1 of argv as integer)) to true\nend run",
            window_id,
        )

    def power(self, action: str) -> None:
        guard_power()
        if action == "lock":
            # Locks when "require password" is immediate, which is the default.
            _run("pmset", "displaysleepnow")
        elif action == "sleep":
            _run("pmset", "sleepnow")
        else:
            verb = "restart" if action == "restart" else "shut down"
            _script(f'tell application "System Events" to {verb}')

    def clipboard_get(self) -> str:
        return _run("pbpaste")

    def clipboard_set(self, text: str) -> None:
        _run("pbcopy", stdin=text)

    def screenshot(self) -> Image:
        if not self._may_capture():
            raise RpcError("unavailable", _PERMISSION + "Screen Recording")
        from PIL import ImageGrab

        return ImageGrab.grab()  # runs `screencapture`

    # -- apps ------------------------------------------------------------------------

    @staticmethod
    def _installed(name: str) -> bool:
        folders = (Path("/Applications"), Path("/System/Applications"), Path.home() / "Applications")
        return any((f / f"{name}.app").exists() for f in folders)

    def detect_apps(self) -> list[App]:
        apps: list[App] = []
        if shutil.which("claude"):
            script = 'tell application "Terminal"\nactivate\ndo script "claude"\nend tell'
            apps.append(App("claude-terminal", "Claude Code", ["osascript", "-e", script], "terminal", "#ff8a1e"))
        candidates = [
            ("browser", ("Google Chrome", "Firefox", "Safari"), "globe", "#3b82f6"),
            ("vscode", ("Visual Studio Code",), "code", "#2f9bff"),
            ("cursor", ("Cursor",), "square-mouse-pointer", "#8b93a1"),
            ("blender", ("Blender",), "box", "#f5792a"),
            ("obs", ("OBS",), "video", "#7c5cff"),
            ("steam", ("Steam",), "gamepad-2", "#66c0f4"),
            ("roblox-studio", ("RobloxStudio",), "blocks", "#00a2ff"),
        ]
        for key, names, icon, color in candidates:
            name = next((n for n in names if self._installed(n)), None)
            if name:
                apps.append(App(key, name, ["open", "-a", name], icon, color))
        apps.append(App("finder", "Finder", ["open", str(Path.home())], "folder", "#f6c343"))
        return apps

    def launch(self, app: App) -> None:
        if shutil.which(app.command[0]) is None:
            raise RpcError("not_found", f"{app.name} is not installed where it used to be")
        try:
            subprocess.Popen(
                app.command, cwd=app.cwd or str(Path.home()), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL, start_new_session=True,
            )  # fmt: skip
        except OSError as e:
            raise RpcError("unavailable", f"{app.name} could not be started") from e

    # -- media: Spotify and Music, because macOS has no public "now playing" interface ----

    @staticmethod
    def _player() -> str | None:
        for name in PLAYERS:
            if _script(f'application "{name}" is running') == "true":
                return name
        return None

    def _state(self) -> MediaState:
        player = self._player()
        if player is None:
            return MediaState()
        source = f"""
        tell application "{player}"
          if player state is stopped then return ""
          set t to current track
          set song to (name of t) & linefeed & (artist of t) & linefeed & (album of t)
          return song & linefeed & (player state as text) & linefeed & (player position) & linefeed & (duration of t)
        end tell"""
        parts = _script(source).split("\n")
        if len(parts) != 6:
            return MediaState()
        title, artist, album, state, position, duration = parts
        try:
            # Decimal commas depend on the language; Spotify counts milliseconds.
            at = float(position.replace(",", "."))
            length = float(duration.replace(",", ".")) / (1000 if player == "Spotify" else 1)
        except ValueError:
            at = length = None
        can = dict.fromkeys(("play", "pause", "toggle", "next", "prev", "shuffle"), True) | {"repeat": player == "Spotify"}
        return MediaState(True, title or None, artist or None, album or None, player, state == "playing", at, length, None, can)

    async def media_state(self) -> MediaState:
        import asyncio

        return await asyncio.to_thread(self._state)

    async def media_command(self, cmd: str) -> None:
        import asyncio

        await asyncio.to_thread(self._command, cmd)

    def _command(self, cmd: str) -> None:
        player = self._player()
        if player is None:
            raise RpcError("unavailable", "nothing is playing")
        spotify = player == "Spotify"
        verbs = {
            "play": "play", "pause": "pause", "toggle": "playpause", "next": "next track", "prev": "previous track",
            "shuffle": "set shuffling to not shuffling" if spotify else "set shuffle enabled to not shuffle enabled",
            "repeat": "set repeating to not repeating" if spotify else None,
        }  # fmt: skip
        verb = verbs[cmd]
        if verb is None:
            raise RpcError("unsupported", f"{player} does not support {cmd} here")
        _script(f'tell application "{player}" to {verb}')

    async def media_art(self, art_id: str) -> bytes | None:
        return None


def _dump() -> str:
    """`python -m pocketos_companion_macos`: a first check on a real Mac."""
    platform = MacPlatform()
    return json.dumps({"features": platform.features(), "gpu": vars(platform.gpu()), "os": platform.os_version()}, indent=2)

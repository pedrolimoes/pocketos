"""Mouse and keyboard through SendInput.

Translation (`text_events`, `key_events`, ...) is separate from sending, so that
it can be tested without touching the user's windows.
"""

from __future__ import annotations

import ctypes
from collections.abc import Iterable, Sequence
from ctypes import wintypes

from pocketos_companion.errors import RpcError

_user32 = ctypes.WinDLL("user32", use_last_error=True)
_ULONG_PTR = ctypes.c_size_t


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", _ULONG_PTR),
    ]  # fmt: skip


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD), ("dwExtraInfo", _ULONG_PTR),
    ]  # fmt: skip


class _UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ("u",)
    _fields_ = [("type", wintypes.DWORD), ("u", _UNION)]


_user32.SendInput.argtypes = (wintypes.UINT, ctypes.POINTER(INPUT), ctypes.c_int)
_user32.SendInput.restype = wintypes.UINT
_user32.VkKeyScanW.argtypes = (wintypes.WCHAR,)
_user32.VkKeyScanW.restype = ctypes.c_short
_user32.MapVirtualKeyW.argtypes = (wintypes.UINT, wintypes.UINT)
_user32.MapVirtualKeyW.restype = wintypes.UINT

MOUSE_MOVE, MOUSE_WHEEL, MOUSE_HWHEEL = 0x0001, 0x0800, 0x1000
_BUTTON = {"left": (0x0002, 0x0004), "right": (0x0008, 0x0010), "middle": (0x0020, 0x0040)}
_EXTENDED, _KEYUP, _UNICODE = 0x0001, 0x0002, 0x0004
_WHEEL_DELTA = 120

VK = {
    "enter": 0x0D, "esc": 0x1B, "tab": 0x09, "space": 0x20, "backspace": 0x08, "delete": 0x2E, "insert": 0x2D,
    "up": 0x26, "down": 0x28, "left": 0x25, "right": 0x27, "home": 0x24, "end": 0x23, "pageup": 0x21,
    "pagedown": 0x22, **{f"f{i}": 0x6F + i for i in range(1, 13)},
}  # fmt: skip
_MOD_VK = {"ctrl": 0xA2, "alt": 0xA4, "shift": 0xA0, "meta": 0x5B}
_EXTENDED_VKS = {0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x2D, 0x2E, 0x5B}


def _vk(vk: int, up: bool) -> INPUT:
    flags = (_EXTENDED if vk in _EXTENDED_VKS else 0) | (_KEYUP if up else 0)
    event = INPUT(type=1)
    event.ki = KEYBDINPUT(vk, _user32.MapVirtualKeyW(vk, 0), flags, 0, 0)
    return event


def _unit(code_unit: int, up: bool) -> INPUT:
    event = INPUT(type=1)
    event.ki = KEYBDINPUT(0, code_unit, _UNICODE | (_KEYUP if up else 0), 0, 0)
    return event


def _mouse(flags: int, dx: int = 0, dy: int = 0, data: int = 0) -> INPUT:
    event = INPUT(type=0)
    event.mi = MOUSEINPUT(dx, dy, data & 0xFFFFFFFF, flags, 0, 0)
    return event


def text_events(text: str) -> list[INPUT]:
    events: list[INPUT] = []
    for ch in text.replace("\r\n", "\n"):
        named = {"\n": "enter", "\r": "enter", "\t": "tab"}.get(ch)
        if named:
            events += [_vk(VK[named], False), _vk(VK[named], True)]
            continue
        raw = ch.encode("utf-16-le")
        for i in range(0, len(raw), 2):
            unit = int.from_bytes(raw[i : i + 2], "little")
            events += [_unit(unit, False), _unit(unit, True)]
    return events


def key_events(key: str, mods: Sequence[str]) -> list[INPUT]:
    held = list(dict.fromkeys(mods))
    vk = VK.get(key)
    if vk is None:
        scan = _user32.VkKeyScanW(key) if len(key) == 1 and ord(key) < 0x10000 else -1
        if scan == -1:
            if held:
                raise RpcError("unsupported", f"the keyboard layout has no key for {key!r}")
            return text_events(key)
        vk, state = scan & 0xFF, scan >> 8
        for bit, mod in ((1, "shift"), (2, "ctrl"), (4, "alt")):
            if state & bit and mod not in held:
                held.append(mod)
    downs = [_vk(_MOD_VK[m], False) for m in held]
    ups = [_vk(_MOD_VK[m], True) for m in reversed(held)]
    return [*downs, _vk(vk, False), _vk(vk, True), *ups]


def move_events(dx: int, dy: int) -> list[INPUT]:
    return [_mouse(MOUSE_MOVE, dx, dy)]


def button_events(button: str, down: bool) -> list[INPUT]:
    return [_mouse(_BUTTON[button][0 if down else 1])]


class Wheel:
    """Turns fractional notches into wheel units and carries the remainder."""

    def __init__(self) -> None:
        self._rest = [0.0, 0.0]

    def events(self, dy: float, dx: float) -> list[INPUT]:
        events = []
        for axis, amount, flag in ((0, dy, MOUSE_WHEEL), (1, dx, MOUSE_HWHEEL)):
            self._rest[axis] += amount * _WHEEL_DELTA
            whole = int(self._rest[axis])
            self._rest[axis] -= whole
            if whole:
                events.append(_mouse(flag, data=whole))
        return events


def send(events: Iterable[INPUT]) -> None:
    batch = list(events)
    if not batch:
        return
    array = (INPUT * len(batch))(*batch)
    if _user32.SendInput(len(batch), array, ctypes.sizeof(INPUT)) != len(batch):
        # Happens on the lock screen, UAC prompts and windows of elevated programs.
        raise RpcError("unavailable", "Windows blocked the input")

"""Windows on screen, clipboard, session and power."""

from __future__ import annotations

import ctypes
import subprocess
import time
from ctypes import wintypes

import psutil
import pywintypes
import win32clipboard
import win32con
import win32gui
import win32process
from pocketos_companion.errors import RpcError
from pocketos_companion.platform_api import Window, guard_power

from . import user_input

_DWMWA_CLOAKED = 14
_dwmapi = ctypes.WinDLL("dwmapi")
_NO_WINDOW = subprocess.CREATE_NO_WINDOW


def _cloaked(hwnd: int) -> bool:
    """Suspended store apps and windows on other virtual desktops look visible but are not."""
    value = wintypes.DWORD()
    _dwmapi.DwmGetWindowAttribute(wintypes.HWND(hwnd), _DWMWA_CLOAKED, ctypes.byref(value), ctypes.sizeof(value))
    return bool(value.value)


def _switchable(hwnd: int) -> bool:
    if not win32gui.IsWindowVisible(hwnd) or not win32gui.GetWindowText(hwnd):
        return False
    style = win32gui.GetWindowLong(hwnd, win32con.GWL_EXSTYLE)
    if style & win32con.WS_EX_TOOLWINDOW:
        return False
    if win32gui.GetWindow(hwnd, win32con.GW_OWNER) and not style & win32con.WS_EX_APPWINDOW:
        return False
    return win32gui.GetClassName(hwnd) != "Progman" and not _cloaked(hwnd)


def _app_of(hwnd: int) -> str:
    try:
        name = psutil.Process(win32process.GetWindowThreadProcessId(hwnd)[1]).name()
    except (psutil.Error, pywintypes.error, ValueError):
        return ""
    return name[:-4] if name.lower().endswith(".exe") else name


def windows() -> list[Window]:
    handles: list[int] = []
    win32gui.EnumWindows(lambda h, _: handles.append(h) or True, None)
    front = win32gui.GetForegroundWindow()
    found = []
    for h in handles:
        try:
            if _switchable(h):
                found.append(Window(f"{h:x}", win32gui.GetWindowText(h), _app_of(h), h == front))
        except pywintypes.error:
            continue  # closed meanwhile
    return found


def focus(window_id: str) -> None:
    try:
        hwnd = int(window_id, 16)
    except ValueError:
        raise RpcError("not_found", "no such window") from None
    try:
        if not win32gui.IsWindow(hwnd) or not _switchable(hwnd):
            raise RpcError("not_found", "no such window")
        if win32gui.IsIconic(hwnd):
            win32gui.ShowWindow(hwnd, win32con.SW_RESTORE)
        # Windows only lets the process that produced the last input take the
        # foreground. A mouse move by zero pixels qualifies and has no effect.
        user_input.send(user_input.move_events(0, 0))
        time.sleep(0.02)
        win32gui.SetForegroundWindow(hwnd)
    except pywintypes.error as e:
        raise RpcError("unavailable", "Windows did not allow switching to that window") from e


def _open_clipboard() -> None:
    for _ in range(10):
        try:
            win32clipboard.OpenClipboard()
            return
        except pywintypes.error:
            time.sleep(0.02)
    raise RpcError("busy", "another program is using the clipboard")


def clipboard_get() -> str:
    _open_clipboard()
    try:
        if not win32clipboard.IsClipboardFormatAvailable(win32con.CF_UNICODETEXT):
            return ""
        return win32clipboard.GetClipboardData(win32con.CF_UNICODETEXT)
    finally:
        win32clipboard.CloseClipboard()


def clipboard_set(text: str) -> None:
    _open_clipboard()
    try:
        win32clipboard.EmptyClipboard()
        win32clipboard.SetClipboardData(win32con.CF_UNICODETEXT, text)
    finally:
        win32clipboard.CloseClipboard()


def power(action: str) -> None:
    guard_power()
    if action == "lock":
        ok = bool(ctypes.WinDLL("user32").LockWorkStation())
    elif action == "sleep":
        ok = bool(ctypes.WinDLL("powrprof").SetSuspendState(False, False, False))
    else:
        flag = "/r" if action == "restart" else "/s"
        ok = subprocess.run(["shutdown.exe", flag, "/t", "5"], creationflags=_NO_WINDOW, check=False).returncode == 0
    if not ok:
        raise RpcError("unavailable", f"Windows refused to {action}")

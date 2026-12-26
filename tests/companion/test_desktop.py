"""Real calls to this computer. They move the pointer, take the focus, start a
program, change the volume and play a silent file, all undone afterwards.

Off by default. Only when nobody uses the computer:
    POCKETOS_LIVE_DESKTOP=1 python -m pytest tests/companion -m desktop

The clipboard is only touched when it is empty, the screen is captured but never
stored, and text is typed only into a window made by the test."""

from __future__ import annotations

import asyncio
import ctypes
import io
import os
import queue
import subprocess
import sys
import threading
import time
import uuid
import wave
from ctypes import wintypes
from pathlib import Path

import pytest

from pocketos_companion.config import App
from pocketos_companion.errors import RpcError

if sys.platform != "win32":
    pytest.skip("Windows only", allow_module_level=True)

if os.environ.get("POCKETOS_LIVE_DESKTOP") != "1":
    pytest.skip("live desktop tests need POCKETOS_LIVE_DESKTOP=1", allow_module_level=True)

import keyring
from pocketos_companion_windows import WindowsPlatform

from pocketos_companion.monitor import Monitor
from pocketos_companion.vault import open_vault

pytestmark = pytest.mark.desktop


@pytest.fixture
def pc() -> WindowsPlatform:
    return WindowsPlatform()


class LastInput(ctypes.Structure):
    _fields_ = [("size", wintypes.UINT), ("time", wintypes.DWORD)]


@pytest.fixture(scope="module")
def nobody_here() -> None:
    """Never move the mouse or take the focus while someone uses the computer."""
    last = LastInput(ctypes.sizeof(LastInput))
    ctypes.windll.user32.GetLastInputInfo(ctypes.byref(last))
    idle = (ctypes.windll.kernel32.GetTickCount() - last.time) / 1000
    if idle < 60:
        pytest.skip(f"the computer is in use (last input {idle:.0f} s ago)")


def cursor() -> tuple[int, int]:
    point = wintypes.POINT()
    ctypes.windll.user32.GetCursorPos(ctypes.byref(point))
    return point.x, point.y


def test_volume(pc: WindowsPlatform, nobody_here: None) -> None:
    level, muted = pc.volume(None, None)
    other = level + 2 if level < 50 else level - 2
    try:
        assert pc.volume(other, None) == (other, muted)
    finally:
        assert pc.volume(level, None) == (level, muted)


def test_mouse(pc: WindowsPlatform, nobody_here: None) -> None:
    before = cursor()
    pc.move(3, 3)
    time.sleep(0.05)
    moved = cursor()
    pc.move(-3, -3)
    assert moved != before


def test_screenshot(pc: WindowsPlatform) -> None:
    assert min(pc.screenshot().size) > 200


def test_clipboard(pc: WindowsPlatform) -> None:
    if ctypes.windll.user32.CountClipboardFormats() != 0:
        pytest.skip("the clipboard is in use")
    pc.clipboard_set("PocketOS \u00e9\U0001f600")
    assert pc.clipboard_get() == "PocketOS \u00e9\U0001f600"
    ctypes.windll.user32.OpenClipboard(None)
    ctypes.windll.user32.EmptyClipboard()
    ctypes.windll.user32.CloseClipboard()


def test_launch(pc: WindowsPlatform, tmp_path: Path) -> None:
    out = tmp_path / "started"
    pc.launch(App("t", "T", [sys.executable, "-c", f"open({str(out)!r}, 'w').close()"]))
    deadline = time.time() + 10
    while not out.exists() and time.time() < deadline:
        time.sleep(0.05)
    assert out.exists()


WINDOW = """
import sys, tkinter as tk
root = tk.Tk(); root.title(sys.argv[1]); root.geometry("260x60+40+40")
entry = tk.Entry(root); entry.pack(); root.bind("<FocusIn>", lambda e: e.widget is root and entry.focus_set())
entry.bind("<FocusIn>", lambda e: print("focused", flush=True))
root.after(8000, root.destroy)
def show(*_): print(ascii(entry.get()), flush=True)
root.bind("<Return>", show); print("ready", flush=True); root.mainloop()
"""


def test_window_focus_and_typing(pc: WindowsPlatform, nobody_here: None) -> None:
    title = f"PocketOS test {uuid.uuid4().hex[:8]}"
    p = subprocess.Popen([sys.executable, "-c", WINDOW, title], stdout=subprocess.PIPE, text=True)
    front = ctypes.windll.user32.GetForegroundWindow()
    try:
        assert p.stdout is not None and p.stdout.readline().strip() == "ready"
        time.sleep(0.5)
        mine = next(w for w in pc.windows() if w.title == title)
        try:
            pc.focus(mine.id)
        except RpcError as e:
            pytest.skip(f"no focus, so nothing is typed: {e.message}")
        lines: queue.Queue[str] = queue.Queue()
        threading.Thread(target=lambda: [lines.put(x.strip()) for x in p.stdout or ()], daemon=True).start()
        try:
            assert lines.get(timeout=3) == "focused"
        except queue.Empty:
            pytest.skip("the text field did not get the focus, so nothing is typed")
        if ctypes.windll.user32.GetForegroundWindow() != int(mine.id, 16):
            pytest.skip("the test window did not get the focus, so nothing is typed")
        pc.type_text("h\u00e9\U0001f600\n")
        assert lines.get(timeout=5) == ascii("h\u00e9\U0001f600")
    finally:
        p.kill()
        p.wait()
        ctypes.windll.user32.SetForegroundWindow(front)


def test_metrics(pc: WindowsPlatform) -> None:
    sample = Monitor(pc).sample()
    print({k: v is not None for k, v in sample.items()}, sample["unsupported"])
    assert sample["cpu"] is not None and sample["ram"] > 0 and sample["disk_total"] > 0


def test_keyring(tmp_path: Path) -> None:
    service = f"PocketOS Companion test {uuid.uuid4().hex}"
    try:
        vault = open_vault(tmp_path, service)
        assert vault.where == "keyring" and not (tmp_path / "master.key").exists()
        assert open_vault(tmp_path, service).open(vault.seal(b"x", "l"), "l") == b"x"
    finally:
        keyring.delete_password(service, "master-key")
    assert keyring.get_password(service, "master-key") is None


async def test_media_session(pc: WindowsPlatform) -> None:
    """Plays a silent file in this process and controls it through the system."""
    playback = pytest.importorskip("winrt.windows.media.playback")
    core = pytest.importorskip("winrt.windows.media.core")
    from winrt.windows.media import MediaPlaybackType
    from winrt.windows.storage.streams import DataWriter, InMemoryRandomAccessStream, RandomAccessStreamReference

    if (await pc.media_state()).available:
        pytest.skip("something of the user's is playing")

    async def stream(data: bytes) -> InMemoryRandomAccessStream:
        s = InMemoryRandomAccessStream()
        writer = DataWriter(s)
        writer.write_bytes(data)
        await writer.store_async()
        writer.detach_stream()
        s.seek(0)
        return s

    sound = io.BytesIO()
    with wave.open(sound, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(8000)
        w.writeframes(bytes(8000 * 2 * 30))
    from PIL import Image

    cover = io.BytesIO()
    Image.new("RGB", (32, 32), (255, 138, 30)).save(cover, "PNG")
    item = playback.MediaPlaybackItem(core.MediaSource.create_from_stream(await stream(sound.getvalue()), "audio/wav"))
    shown = item.get_display_properties()
    shown.type = MediaPlaybackType.MUSIC
    shown.music_properties.title, shown.music_properties.artist = "Silence", "PocketOS"
    shown.thumbnail = RandomAccessStreamReference.create_from_stream(await stream(cover.getvalue()))
    item.apply_display_properties(shown)
    player = playback.MediaPlayer()
    player.volume = 0
    player.source = item
    try:
        player.play()
        for _ in range(60):
            state = await pc.media_state()
            if state.playing and state.title == "Silence" and state.art_id:
                break
            await asyncio.sleep(0.1)
        assert (state.title, state.artist, state.playing) == ("Silence", "PocketOS", True), state
        assert state.duration == 30 and state.position is not None and state.art_id
        assert await pc.media_art(state.art_id) == cover.getvalue()
        await pc.media_command("pause")
        await asyncio.sleep(0.5)
        assert (await pc.media_state()).playing is False
    finally:
        player.pause()
        player.close()

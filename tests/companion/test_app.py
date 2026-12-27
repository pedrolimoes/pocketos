"""Starting, showing and closing the companion as an app. Opens no window."""

from __future__ import annotations

import plistlib
import re
import subprocess
import sys
import threading
import uuid
from collections.abc import Iterator
from pathlib import Path
from types import SimpleNamespace

import pytest

from pocketos_companion import launch, paths
from pocketos_companion.cli import main as cli

windows = pytest.mark.skipif(sys.platform != "win32", reason="Windows only")
macos = pytest.mark.skipif(sys.platform != "darwin", reason="macOS only")


def test_command_from_source(tmp_path: Path) -> None:
    command = launch.command(tmp_path, "run")
    assert Path(command[0]).stem.lower().startswith("python") and command[1:] == [
        "-m", "pocketos_companion", "--config-dir", str(tmp_path), "run",
    ]  # fmt: skip
    assert "--config-dir" not in launch.command(paths.default_config_dir(), "run")


def test_command_when_packaged(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "platform", "win32")
    monkeypatch.setattr(sys, "executable", str(tmp_path / launch.CONSOLE_EXE))
    (tmp_path / launch.WINDOW_EXE).touch()
    # Never the console program, which would open a black window.
    assert launch.command(paths.default_config_dir(), "run") == [str(tmp_path / launch.WINDOW_EXE), "run"]


def test_command_in_the_mac_app(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "platform", "darwin")
    window, service = tmp_path / "PocketOS Companion", tmp_path / "pocketos-companion"
    for program in (window, service):
        program.touch()
    monkeypatch.setattr(sys, "executable", str(window))
    default = paths.default_config_dir()
    assert launch.command(default, "run") == [str(service), "run"]  # a second Dock icon otherwise
    monkeypatch.setattr(sys, "executable", str(service))
    assert launch.command(default, "gui", "--background") == [str(window), "gui", "--background"]


def test_mac_autostart(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    from pocketos_companion_macos import autostart

    monkeypatch.setattr(autostart, "AGENTS", tmp_path / "LaunchAgents")
    folder, other = tmp_path / "with space", tmp_path / "other"
    assert autostart.state(folder) == "off"
    autostart.turn(False, folder)  # nothing to remove is not an error
    autostart.turn(True, folder)
    assert autostart.state(folder) == "on" and autostart.state(other) == "off"
    agent = plistlib.loads(autostart._file().read_bytes())
    assert agent["ProgramArguments"][-4:] == ["--config-dir", str(folder), "gui", "--background"] and agent["RunAtLoad"]
    autostart.turn(False, other)  # the entry of another copy stays
    assert autostart.state(folder) == "on"
    autostart.turn(False, folder)
    assert autostart.state(folder) == "off" and not autostart._file().exists()
    autostart._file().write_text("damaged")
    assert autostart.state(folder) == "off"

    monkeypatch.setattr(autostart, "command", lambda *a: ["/Volumes/PocketOS Companion/PocketOS Companion.app/Contents/MacOS/x"])
    with pytest.raises(OSError, match="Applications"):  # it would be gone at the next sign-in
        autostart.turn(True, folder)


def test_mac_button() -> None:
    """On a window that is never shown."""
    import tkinter as tk

    from pocketos_companion.gui_kit import TextButton

    root = tk.Tk()
    root.withdraw()
    pressed: list[int] = []
    b = TextButton(root, lambda: pressed.append(1), text="Press", bg="#111111", activebackground="#222222", activeforeground="#333333")
    for x in (0, -5):  # the second one is let go outside of it
        b._released(SimpleNamespace(x=x, y=0))  # type: ignore[arg-type]  # Tk sends nothing to a hidden window
    assert len(pressed) == 1
    b.invoke()
    assert len(pressed) == 2
    root.destroy()


@macos
def test_one_mac_window(tmp_path: Path) -> None:
    """The window is another process here, because it is spoken to with signals."""
    from pocketos_companion_macos.instance import Instance, close_window

    script = """
import sys, time
from pathlib import Path
from pocketos_companion_macos.instance import Instance
i = Instance(Path(sys.argv[1]))
i.listen(lambda: print("show", flush=True), lambda: (print("quit", flush=True), sys.exit()))
print(i.first, flush=True)
class Slow:  # deleted late in Python's shutdown, while the request to quit is repeated
    def __del__(self, sleep=time.sleep): sleep(0.7)
_slow = Slow()
while True: time.sleep(0.05)
"""
    assert close_window(tmp_path)  # there is none
    window = subprocess.Popen([sys.executable, "-c", script, str(tmp_path)], stdout=subprocess.PIPE, text=True)
    try:
        assert window.stdout is not None and window.stdout.readline() == "True\n"
        assert not Instance(tmp_path, show=False).first
        assert not Instance(tmp_path).first and window.stdout.readline() == "show\n"
        assert close_window(tmp_path) and window.stdout.readline() == "quit\n"
        assert window.wait(3) == 0 and Instance(tmp_path).first  # the old file does not block a new window
    finally:
        window.kill()


@pytest.fixture
def registry(monkeypatch: pytest.MonkeyPatch) -> Iterator[None]:
    """A private place in the registry, so that no test touches what really starts at sign-in."""
    import winreg

    from pocketos_companion_windows import autostart

    base = rf"Software\PocketOS-test-{uuid.uuid4().hex}"
    monkeypatch.setattr(autostart, "RUN", base + r"\Run")
    monkeypatch.setattr(autostart, "APPROVED", base + r"\Approved")
    yield
    for key in (base + r"\Run", base + r"\Approved", base):
        try:
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
        except FileNotFoundError:
            pass


@windows
def test_autostart(registry: None, tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]) -> None:
    import winreg

    from pocketos_companion_windows import autostart

    folder = tmp_path / "with space"
    assert autostart.state(folder) == "off"
    autostart.turn(False, folder)  # nothing to remove is not an error
    assert cli(["--config-dir", str(folder), "autostart", "on"]) == 0
    assert "is on" in capsys.readouterr().out and autostart.state(folder) == "on"
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, autostart.RUN) as k:
        line = winreg.QueryValueEx(k, autostart.NAME)[0]
    assert line.endswith(f'--config-dir "{folder}" gui --background')

    for first, expected in ((3, "blocked"), (2, "on")):  # what Task Manager writes
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, autostart.APPROVED) as k:
            winreg.SetValueEx(k, autostart.NAME, 0, winreg.REG_BINARY, bytes([first]) + bytes(11))
        assert autostart.state(folder) == expected

    other = tmp_path / "other"  # another copy neither shows as on nor removes this one
    assert autostart.state(other) == "off"
    autostart.turn(False, other)
    assert autostart.state(folder) == "on"
    autostart.turn(False, folder)
    assert autostart.state(folder) == "off"


@windows
def test_one_window(tmp_path: Path) -> None:
    from pocketos_companion_windows.instance import Instance, close_window

    assert close_window(tmp_path)  # there is none
    first = Instance(tmp_path)
    shown, closed = threading.Event(), threading.Event()
    first.listen(shown.set, closed.set)
    assert first.first and Instance(tmp_path / "other").first
    assert not Instance(tmp_path, show=False).first and not shown.wait(0.3)  # sign-in does not open it
    assert not Instance(tmp_path).first and shown.wait(3)
    assert not close_window(tmp_path, timeout=0.5) and closed.wait(3)  # asked to close, but still there


def test_quit_stops_the_service(tmp_path: Path) -> None:
    folder = tmp_path / "config"
    folder.mkdir()
    (folder / "config.json").write_text('{"port": 0}')
    service = subprocess.Popen(
        [sys.executable, "-m", "pocketos_companion", "--config-dir", str(folder), "run"], stdout=subprocess.PIPE, text=True
    )
    try:
        assert service.stdout is not None and re.search("on port", service.stdout.readline())
        assert cli(["--config-dir", str(folder), "quit"]) == 0
        assert service.wait(1) == 0  # quit returned only after the process had ended
    finally:
        service.kill()
    assert cli(["--config-dir", str(folder), "quit"]) == 0  # nothing left to stop


def test_settings_page_on_a_mac(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Its cards and buttons, built on any system in a window that is never shown."""
    import tkinter as tk

    from pocketos_companion import gui, gui_kit

    window = gui.Window(tmp_path)
    try:
        monkeypatch.setattr(gui_kit, "sys", SimpleNamespace(platform="darwin"))
        window.kit = gui_kit.Kit(window.root)
        asked: list[str] = []
        monkeypatch.setattr(window, "_ask_permission", asked.append)
        window._draw_settings({
            "name": "Mac", "port": 1, "address": "10.0.0.2", "lan": True, "dry_run_power": False, "key_storage": "keyring",
            "config_dir": "/x", "background": None, "autostart": "on", "permissions": {"control": False, "screen": True},
        })  # fmt: skip

        def every(widget: tk.Misc) -> Iterator[tk.Misc]:
            yield widget
            for child in widget.winfo_children():
                yield from every(child)

        texts = {str(w.cget("text")): w for w in every(window._body.inner) if isinstance(w, tk.Label)}
        assert {"Accessibility", "Screen Recording", "Allow", "Allowed", "Start when I sign in"} <= texts.keys()
        assert isinstance(texts["Allow"], gui_kit.TextButton)
        texts["Allow"].invoke()
        assert asked == ["control"]
    finally:
        window.root.destroy()

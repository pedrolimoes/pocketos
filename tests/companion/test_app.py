"""Starting, showing and closing the companion as an app. Opens no window."""

from __future__ import annotations

import re
import subprocess
import sys
import threading
import uuid
from collections.abc import Iterator
from pathlib import Path

import pytest

from pocketos_companion import launch, paths
from pocketos_companion.cli import main as cli

windows = pytest.mark.skipif(sys.platform != "win32", reason="Windows only")


def test_command_from_source(tmp_path: Path) -> None:
    command = launch.command(tmp_path, "run")
    assert Path(command[0]).stem.lower().startswith("python") and command[1:] == [
        "-m", "pocketos_companion", "--config-dir", str(tmp_path), "run",
    ]  # fmt: skip
    assert "--config-dir" not in launch.command(paths.default_config_dir(), "run")


def test_command_when_packaged(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(sys, "frozen", True, raising=False)
    monkeypatch.setattr(sys, "executable", str(tmp_path / launch.CONSOLE_EXE))
    (tmp_path / launch.WINDOW_EXE).touch()
    # Never the console program, which would open a black window.
    assert launch.command(paths.default_config_dir(), "run") == [str(tmp_path / launch.WINDOW_EXE), "run"]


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

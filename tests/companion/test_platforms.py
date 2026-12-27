"""Platform code: translation without sending, detection, and the pure macOS helpers."""

from __future__ import annotations

import sys
from pathlib import Path
from types import SimpleNamespace
from typing import Any

import pocketos_companion_macos as mac
import pytest
from pocketos_companion_macos import key_code, parse_ioreg, parse_volume
from pocketos_companion_macos import shell as mac_shell

from pocketos_companion.config import ICONS, App, _check_look
from pocketos_companion.errors import RpcError
from pocketos_companion.platform_api import NAMED_KEYS, Platform

windows_only = pytest.mark.skipif(sys.platform != "win32", reason="needs Windows")


def test_macos_helpers() -> None:
    assert parse_ioreg('"Device Utilization %"=7 ... "Device Utilization %" = 23') == 23
    assert parse_ioreg("nothing") is None
    assert parse_volume("output volume:44, input volume:50, alert volume:100, output muted:true") == (44, True)
    with pytest.raises(RpcError):
        parse_volume("output volume:missing value, output muted:missing value")
    assert key_code("c") == (8, False) and key_code("C") == (8, True) and key_code("\u00e9") is None
    assert all(key_code(k) for k in NAMED_KEYS)


class FakeQuartz:
    """Records events. Every constant is its own name."""

    def __init__(self) -> None:
        self.at = SimpleNamespace(x=10.0, y=20.0)
        self.posted: list[dict[str, Any]] = []

    def __getattr__(self, name: str) -> str:
        assert name.startswith("k"), name
        return name

    def CGPreflightPostEventAccess(self) -> bool:
        return True

    def CGEventCreate(self, source: None) -> dict[str, Any]:
        return {}

    def CGEventGetLocation(self, event: dict[str, Any]) -> SimpleNamespace:
        return self.at

    def CGEventCreateMouseEvent(self, source: None, kind: str, point: Any, button: str) -> dict[str, Any]:
        return {"kind": kind}

    def CGEventCreateKeyboardEvent(self, source: None, code: int, down: bool) -> dict[str, Any]:
        return {"code": code, "down": down}

    def CGEventSetIntegerValueField(self, event: dict[str, Any], field: str, value: int) -> None:
        event[field] = value

    def CGEventSetFlags(self, event: dict[str, Any], flags: int) -> None:
        event["flags"] = flags

    def CGEventPost(self, tap: str, event: dict[str, Any]) -> None:
        self.posted.append(event)


def test_macos_input(monkeypatch: pytest.MonkeyPatch) -> None:
    quartz, now = FakeQuartz(), [100.0]
    monkeypatch.setattr(mac, "Quartz", quartz)
    monkeypatch.setattr(mac.time, "monotonic", lambda: now[0])
    p = mac.MacPlatform()

    def click(button: str = "left") -> int:
        quartz.posted.clear()
        p.button(button, True)
        p.button(button, False)
        counts = {e["kCGMouseEventClickState"] for e in quartz.posted}
        assert len(quartz.posted) == 2 and len(counts) == 1  # the release belongs to the press
        return counts.pop()

    assert [click(), click(), click()] == [1, 2, 3]
    assert [click("right"), click()] == [1, 1]
    now[0] += 1
    assert click() == 1  # too late for a double click
    quartz.at = SimpleNamespace(x=90.0, y=20.0)
    assert click() == 1  # somewhere else

    quartz.posted.clear()
    p.press_key("c", ("meta",))
    assert quartz.posted == [{"code": 8, "down": d, "flags": 1 << 20} for d in (True, False)]


def test_macos_answers(monkeypatch: pytest.MonkeyPatch) -> None:
    """How the output of the system's tools is read. The tools themselves only exist on a Mac."""
    p, asked = mac.MacPlatform(), []
    answers = {"every process": "12\tFinder\tfalse\n99\tMail, Inc\ttrue"}

    def script(source: str, *args: str) -> str:
        asked.append((source, args))
        return next((a for k, a in answers.items() if k in source), "")

    monkeypatch.setattr(mac, "_script", script)
    assert [(w.id, w.app, w.active) for w in p.windows()] == [("12", "Finder", False), ("99", "Mail, Inc", True)]
    p.focus("99")
    assert asked[-1][1] == ("99",)
    with pytest.raises(RpcError):
        p.focus("5")
    assert not p._state().available
    answers['"Spotify" is running'] = "true"
    answers['tell application "Spotify"'] = "Song\nBand\nAlbum\nplaying\n12,5\n200000"
    state = p._state()
    assert (state.title, state.artist, state.playing, state.position, state.duration) == ("Song", "Band", True, 12.5, 200.0)
    # Values from a device are arguments, never part of a script.
    assert all("99" not in source for source, _ in asked)


def test_macos_apps_are_valid(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(mac.MacPlatform, "_installed", staticmethod(lambda name: True))
    monkeypatch.setattr(mac.shutil, "which", lambda name: "/bin/" + name)
    apps = mac.MacPlatform().detect_apps()
    assert len({a.id for a in apps}) == len(apps) == 9
    for app in apps:
        _check_look("app", app)


def test_search_path(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("SHELL", "/bin/zsh")
    called = []

    def run(command: list[str], **options: Any) -> SimpleNamespace:
        called.append(command)
        return SimpleNamespace(stdout="Welcome back!\n/Users/me/.nvm/bin:/usr/bin:relative\n")

    monkeypatch.setattr(mac_shell.subprocess, "run", run)
    folders = mac_shell.search_path("/usr/bin:/bin").split(":")
    assert folders[:3] == ["/Users/me/.nvm/bin", "/usr/bin", "/bin"] and called[0][0] == "/bin/zsh"
    assert "/opt/homebrew/bin" in folders and "relative" not in folders and len(set(folders)) == len(folders)

    def broken(command: list[str], **options: Any) -> None:
        raise mac_shell.subprocess.TimeoutExpired(command, 5)

    monkeypatch.setattr(mac_shell.subprocess, "run", broken)
    assert mac_shell.search_path("/usr/bin").startswith("/usr/bin:")


async def test_a_platform_without_support_says_so() -> None:
    p = Platform()
    for call in (lambda: p.move(1, 1), p.windows, p.screenshot, lambda: p.power("lock"), p.clipboard_get):
        with pytest.raises(RpcError) as e:
            call()
        assert e.value.code == "unsupported"
    assert not any(p.features().values())


@windows_only
def test_key_translation() -> None:
    from pocketos_companion_windows import user_input as u

    def keys(events: list[u.INPUT]) -> list[tuple[int, bool]]:
        assert all(e.type == 1 for e in events)
        return [(e.ki.wVk, bool(e.ki.dwFlags & 2)) for e in events]

    assert keys(u.key_events("enter", ())) == [(0x0D, False), (0x0D, True)]
    assert keys(u.key_events("f4", ("alt",))) == [(0xA4, False), (0x73, False), (0x73, True), (0xA4, True)]
    shifted = keys(u.key_events("A", ()))
    assert shifted[0] == (0xA0, False) and shifted[-1] == (0xA0, True) and (ord("A"), False) in shifted
    assert all(u.key_events(k, ()) for k in NAMED_KEYS)
    assert u.key_events("left", ())[0].ki.dwFlags & 1  # an extended key, not the number pad
    units = [(e.ki.wScan, bool(e.ki.dwFlags & 2)) for e in u.text_events("\u00e9\U0001f600")]
    assert units == [(0xE9, False), (0xE9, True), (0xD83D, False), (0xD83D, True), (0xDE00, False), (0xDE00, True)]
    assert keys(u.text_events("\r\n")) == [(0x0D, False), (0x0D, True)]
    with pytest.raises(RpcError):
        u.key_events("\u6f22", ("ctrl",))


@windows_only
def test_wheel_keeps_fractions() -> None:
    from pocketos_companion_windows import user_input as u

    wheel = u.Wheel()
    assert [len(wheel.events(0.005, 0)) for _ in range(3)] == [0, 1, 0]
    down = wheel.events(-1, 0)[0]
    assert down.mi.mouseData > 0x80000000 and down.mi.dwFlags == u.MOUSE_WHEEL


@windows_only
def test_detected_apps_exist() -> None:
    from pocketos_companion_windows import programs

    apps = programs.detect()
    assert "explorer" in [a.id for a in apps]
    for app in apps:
        assert app.icon in ICONS and programs.resolve(app.command[0]), app


@windows_only
def test_program_paths(tmp_path: Path) -> None:
    from pocketos_companion_windows import programs

    for version in ("v1", "v2"):
        (tmp_path / version).mkdir()
        (tmp_path / version / "x.exe").touch()
    assert programs.resolve(str(tmp_path / "v*" / "x.exe")) in {str(tmp_path / v / "x.exe") for v in ("v1", "v2")}
    assert programs.resolve(str(tmp_path / "gone.exe")) is None
    with pytest.raises(RpcError) as e:
        programs.launch(App("x", "X", [str(tmp_path / "gone.exe")]))
    assert e.value.code == "not_found"

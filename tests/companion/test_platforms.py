"""Platform code: translation without sending, detection, and the pure macOS helpers."""

from __future__ import annotations

import sys
from pathlib import Path

import pytest
from pocketos_companion_macos import key_code, parse_ioreg, parse_volume

from pocketos_companion.config import ICONS, App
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

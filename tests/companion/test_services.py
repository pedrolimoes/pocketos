"""Computer, input, media, monitor and files, through a connection."""

from __future__ import annotations

import asyncio
import io
import json
import os
import struct
import sys
from pathlib import Path

import pytest
from conftest import Connect, FakePlatform, until
from PIL import Image

from pocketos_companion.admin import AdminError, AdminServer
from pocketos_companion.capabilities import ALL
from pocketos_companion.config import App, ConfigError, ConfigStore, Folder, Macro, parse
from pocketos_companion.control import Power
from pocketos_companion.errors import RpcError
from pocketos_companion.files import confine
from pocketos_companion.images import to_rgb565
from pocketos_companion.service import Service
from pocketos_companion.testclient import CallError, Client
from pocketos_companion.vault import VaultError, open_vault


async def refused(client: Client, method: str, **params: object) -> str:
    with pytest.raises(CallError) as e:
        await client.call(method, **params)
    return e.value.code


async def test_info(client: Client) -> None:
    info = await client.call("pc.info")
    assert info["gpu"] == "Fake GPU" and info["features"]["power"] is True and info["dry_run"] is False
    assert info["ram_total"] > 0 and info["cores"] > 0
    assert all(len(m) == 17 for m in info["macs"])


async def test_apps(client: Client, platform: FakePlatform) -> None:
    assert (await client.call("pc.apps"))["apps"] == [
        {"id": "browser", "name": "Browser", "icon": "globe", "color": "#3b82f6"}  # and never the command
    ]
    await client.call("pc.launch", id="browser")
    assert platform.calls == [("launch", "browser")]


async def test_windows(client: Client, platform: FakePlatform) -> None:
    windows = (await client.call("pc.windows"))["windows"]
    assert len(windows) == 24 and windows[0]["title"] == "Title evil" and len(windows[1]["title"]) <= 200
    await client.call("pc.focus", id="a1")
    assert await refused(client, "pc.focus", id="ffff") == "not_found"


async def test_volume(client: Client) -> None:
    assert await client.call("pc.volume") == {"level": 40, "muted": False}
    assert await client.call("pc.volume", level=55, muted=True) == {"level": 55, "muted": True}


async def test_input(client: Client, platform: FakePlatform) -> None:
    await client.call("input.move", dx=9999, dy=-9999.4)
    await client.call("input.button", button="left", action="double")
    await client.call("input.scroll", dy=-0.5)
    await client.call("input.text", text="h\u00e9 \U0001f600\n")
    await client.call("input.key", key="c", mods=["ctrl", "ctrl"])
    await client.call("input.key", key=" ")
    press = [("button", "left", True), ("button", "left", False)]
    assert platform.calls == [
        ("move", 400, -400), *press, *press, ("scroll", -0.5, 0.0), ("text", "h\u00e9 \U0001f600\n"),
        ("key", "c", ("ctrl",)), ("key", "space", ()),
    ]  # fmt: skip


async def test_held_buttons_are_released(service: Service, platform: FakePlatform, connect: Connect) -> None:
    client = await connect(set(ALL))
    await client.call("input.button", button="left", action="down")
    await client.call("input.button", button="right", action="down")
    await client.call("input.button", button="right", action="up")
    client.writer.transport.abort()  # the link is lost without a word
    await until(lambda: platform.calls[-1] == ("button", "left", False))
    assert platform.calls.count(("button", "right", False)) == 1


async def test_held_buttons_are_released_with_the_capability(
    service: Service, platform: FakePlatform, client: Client
) -> None:
    await client.call("input.button", button="left", action="down")
    service.set_caps(client.creds.device_id, {"input.control": False})
    assert platform.calls[-1] == ("button", "left", False)


async def test_power_needs_confirmation(service: Service, platform: FakePlatform, client: Client) -> None:
    service.config.current.dry_run_power = True
    asked = await client.call("pc.power", action="shutdown")
    assert asked["expires_in"] == 15
    assert await refused(client, "pc.power_confirm", confirm="wrong") == "confirm_required"
    assert await refused(client, "pc.power_confirm", confirm=asked["confirm"]) == "confirm_required"  # used up
    asked = await client.call("pc.power", action="restart")
    assert await client.call("pc.power_confirm", confirm=asked["confirm"]) == {"done": True, "dry_run": True}
    assert await refused(client, "pc.power_confirm", confirm=asked["confirm"]) == "confirm_required"
    assert (await client.call("pc.power", action="lock"))["done"] is True
    assert platform.calls == []


async def test_power_token_expires(service: Service, platform: FakePlatform) -> None:
    now = [0.0]
    power = Power(platform, service.config, service.audit, lambda: now[0])
    asked = await power.request("d", "sleep")
    now[0] = 16
    with pytest.raises(RpcError) as e:
        await power.confirm("d", asked["confirm"])
    assert e.value.code == "confirm_required" and platform.calls == []
    asked = await power.request("d", "sleep")
    with pytest.raises(RpcError):
        await power.confirm("other device", asked["confirm"])


async def test_real_power_is_impossible_in_tests(client: Client) -> None:
    assert await refused(client, "pc.power", action="lock") == "internal"
    if sys.platform == "win32":
        from pocketos_companion_windows import desktop

        for action in ("lock", "sleep", "restart", "shutdown"):
            with pytest.raises(RuntimeError):
                desktop.power(action)


async def test_clipboard(client: Client, platform: FakePlatform, service: Service) -> None:
    platform.clipboard = "\u00e9" * 3000
    text = (await client.call("pc.clipboard_get"))["text"]
    assert text == "\u00e9" * 2048
    platform.clipboard = "\x01" * 4096  # six bytes each in JSON
    assert (await client.call("pc.clipboard_get"))["text"]
    await client.call("pc.clipboard_set", text="secret words")
    assert platform.clipboard == "secret words"
    assert "secret words" not in json.dumps(service.audit.tail(100))


async def test_screenshot(client: Client) -> None:
    info = await client.call("pc.screenshot", w=320, h=240)
    assert (info["w"], info["h"], info["size"], info["fmt"]) == (320, 180, 320 * 180 * 2, "rgb565le")
    pixels = await client.transfer(info)
    assert pixels == struct.pack("<H", 0xF800) * (320 * 180)


async def test_background(service: Service, connect: Connect, tmp_path: Path) -> None:
    device = await connect(set())  # no permission is needed: the user chose the picture for it
    assert await refused(device, "pc.background", w=240, h=320) == "not_found"
    admin = AdminServer(service)
    photo = Image.new("RGB", (400, 200), (255, 0, 0))  # stored lying on its side, as phones do
    photo.paste((0, 0, 255), (200, 0, 400, 200))
    exif = Image.Exif()
    exif[0x0112] = 6  # turn right
    exif[0x010F] = "Secret camera"
    photo.save(tmp_path / "private name.jpg", quality=95, exif=exif)
    await admin.cmd_background__set({"path": str(tmp_path / "private name.jpg")})
    kept = (service.config_dir / "background.jpg").read_bytes()
    assert b"Secret" not in kept and b"Exif" not in kept
    assert "private name" not in str(service.audit.tail(20))

    info = await device.call("pc.background", w=240, h=320)
    assert (info["w"], info["h"], info["size"], info["fmt"]) == (240, 320, 240 * 320 * 2, "rgb565le")
    pixels = struct.unpack("<76800H", await device.transfer(info))
    top, bottom = pixels[240 * 10 + 120], pixels[240 * 310 + 120]
    assert top >> 11 > 28 and top & 31 < 3 and bottom >> 11 < 3 and bottom & 31 > 28
    assert await refused(device, "pc.background", w=240, h=321) == "bad_request"

    (tmp_path / "notes.txt").write_text("not a picture")
    for bad in ("notes.txt", "missing.png"):
        with pytest.raises(AdminError, match="cannot be used"):
            await admin.cmd_background__set({"path": str(tmp_path / bad)})
    assert (service.config_dir / "background.jpg").read_bytes() == kept  # a mistake keeps the old one
    await admin.cmd_background__remove({})
    assert await refused(device, "pc.background", w=240, h=320) == "not_found"


def test_rgb565() -> None:
    image = Image.new("RGB", (3, 1))
    image.putdata([(255, 0, 0), (0, 255, 0), (8, 4, 8)])
    assert struct.unpack("<3H", to_rgb565(image)) == (0xF800, 0x07E0, 0x0821)


async def test_macros(service: Service, client: Client, platform: FakePlatform) -> None:
    steps = [{"launch": "browser"}, {"delay": 10}, {"key": "t", "mods": ["ctrl"]}, {"text": "hi"}, {"media": "pause"}, {"volume": 5}]
    service.config.current.macros = [Macro("m1", "Morning", steps)]
    assert (await client.call("pc.macros"))["macros"][0]["name"] == "Morning"
    await client.call("pc.macro_run", id="m1")
    await until(lambda: platform.volume_state[0] == 5)
    assert platform.calls == [("launch", "browser"), ("key", "t", ("ctrl",)), ("text", "hi"), ("media", "pause")]
    assert await refused(client, "pc.macro_run", id="m2") == "not_found"


# -- media and monitor ------------------------------------------------------------------


async def test_media(client: Client, platform: FakePlatform) -> None:
    state = await client.call("media.get")
    assert state["title"] == "Song" and state["album"] is None and state["duration"] == 200
    await client.call("media.cmd", cmd="next")
    assert platform.calls == [("media", "next")]
    art = io.BytesIO()
    Image.new("RGB", (400, 200), (0, 0, 255)).save(art, "PNG")
    platform.art = art.getvalue()
    info = await client.call("media.art", size=160)
    assert (info["w"], info["h"]) == (160, 80)
    assert await client.transfer(info) == struct.pack("<H", 0x001F) * (160 * 80)
    platform.art = b"not an image"
    assert await refused(client, "media.art", size=160) == "not_found"


async def test_media_events_only_on_change(client: Client, platform: FakePlatform, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr("pocketos_companion.media_watch.INTERVAL", 0.05)
    await client.call("media.subscribe", on=True)
    assert (await client.event("media.state"))["title"] == "Song"
    await asyncio.sleep(0.3)
    assert client.events.empty()
    platform.media.title = "Next"
    assert (await client.event("media.state"))["title"] == "Next"
    platform.media.position = 100.0  # a jump
    assert (await client.event("media.state"))["position"] == 100
    await client.call("media.subscribe", on=False)
    platform.media.title = "Third"
    await asyncio.sleep(0.2)
    assert client.events.empty()


FIELDS = {
    "ts", "cpu", "gpu", "ram", "ram_used", "ram_total", "cpu_temp", "gpu_temp", "disk_used", "disk_total", "disk_name",
    "net_down", "net_up", "uptime", "battery", "charging", "unsupported",
}  # fmt: skip


async def test_monitor(client: Client) -> None:
    sample = await client.call("monitor.get")
    assert set(sample) == FIELDS
    assert 0 <= sample["cpu"] <= 100 and 0 < sample["ram"] <= 100 and sample["gpu"] == 12
    for name in FIELDS - {"unsupported"}:  # null always comes with a reason
        assert (sample[name] is None) == (name in sample["unsupported"]), name


async def test_monitor_subscription(client: Client) -> None:
    await client.call("monitor.subscribe", interval_ms=500)
    first = await client.event("monitor.sample")
    second = await client.event("monitor.sample")
    assert second["uptime"] >= first["uptime"]
    await client.call("monitor.subscribe", interval_ms=0)
    await asyncio.sleep(0.7)
    assert client.events.empty()


async def test_processes(client: Client) -> None:
    rows = (await client.call("monitor.processes", sort="ram", limit=5))["processes"]
    assert len(rows) == 5 and rows == sorted(rows, key=lambda r: -r["ram"]) and set(rows[0]) == {"name", "cpu", "ram"}


# -- files ---------------------------------------------------------------------------------


@pytest.fixture
def root(service: Service, tmp_path: Path) -> Path:
    folder = tmp_path / "shared"
    (folder / "sub").mkdir(parents=True)
    (folder / "a.txt").write_text("hello", "utf-8")
    (tmp_path / "secret.txt").write_text("secret", "utf-8")
    (tmp_path / "shared-other").mkdir()
    service.config.current.file_roots.append(Folder("r", "Shared", str(folder)))
    return folder


async def test_listing(client: Client, root: Path) -> None:
    assert (await client.call("files.roots"))["roots"] == [{"id": "r", "name": "Shared"}]
    listing = await client.call("files.list", root="r", path="")
    assert [(e["name"], e["dir"], e["size"]) for e in listing["entries"]] == [("sub", True, 0), ("a.txt", False, 5)]
    for i in range(130):
        (root / "sub" / f"{i:03}.txt").touch()
    listing = await client.call("files.list", root="r", path="sub")
    assert len(listing["entries"]) == 100 and listing["truncated"] is True
    assert await refused(client, "files.list", root="r", path="a.txt") == "bad_request"
    assert await refused(client, "files.list", root="x", path="") == "not_found"


async def test_long_names_still_fit_a_frame(client: Client, root: Path) -> None:
    for i in range(100):
        (root / "sub" / f"{i:03}{'\u00e9' * 90}").touch()
    assert (await client.call("files.list", root="r", path="sub"))["truncated"] is True


@pytest.mark.parametrize(
    "path",
    ["../secret.txt", "sub/../../secret.txt", "..\\secret.txt", "/etc/passwd", "C:/Windows/win.ini", "C:secret.txt",
     "\\\\server\\share", "../shared-other", "a\0b"],
)  # fmt: skip
async def test_traversal_is_denied(client: Client, root: Path, path: str) -> None:
    for method in ("files.read", "files.list"):
        assert await refused(client, method, root="r", path=path) == "denied"


@pytest.mark.skipif(os.name != "nt", reason="alternate data streams are a Windows feature")
async def test_streams_are_denied(client: Client, root: Path) -> None:
    (root / "a.txt:hidden").write_text("x")
    assert await refused(client, "files.read", root="r", path="a.txt:hidden") == "denied"


def _link(link: Path, target: Path) -> None:
    """A symlink, or a junction where Windows does not allow symlinks."""
    try:
        link.symlink_to(target, target_is_directory=target.is_dir())
    except OSError:
        if not target.is_dir():
            pytest.skip("no permission to create file symlinks")
        import _winapi

        _winapi.CreateJunction(str(target), str(link))


async def test_links_cannot_leave_the_root(client: Client, root: Path, tmp_path: Path) -> None:
    _link(root / "out", tmp_path)
    _link(root / "in", root / "sub")
    (root / "sub" / "b.txt").write_text("inside", "utf-8")
    assert await refused(client, "files.read", root="r", path="out/secret.txt") == "denied"
    assert await refused(client, "files.read", root="r", path="out/does-not-exist") == "denied"
    assert await refused(client, "files.list", root="r", path="out") == "denied"
    assert (await client.call("files.read", root="r", path="in/b.txt"))["text"] == "inside"
    names = [e["name"] for e in (await client.call("files.list", root="r", path=""))["entries"]]
    assert "in" in names and "out" not in names


async def test_file_symlink_cannot_leave_the_root(client: Client, root: Path, tmp_path: Path) -> None:
    _link(root / "s.txt", tmp_path / "secret.txt")
    assert await refused(client, "files.read", root="r", path="s.txt") == "denied"


async def test_reading_in_chunks(client: Client, root: Path) -> None:
    text = "z" + "\u00e9\u20ac\U0001f600\"\n" * 4000
    (root / "big.txt").write_text(text, "utf-8", newline="")
    got, offset = "", 0
    while offset is not None:
        part = await client.call("files.read", root="r", path="big.txt", offset=offset)
        got, offset = got + part["text"], part["next"]
    assert got == text


async def test_reading_worst_cases(client: Client, root: Path) -> None:
    (root / "lines").write_text("\n" * 20000, newline="")
    assert (await client.call("files.read", root="r", path="lines"))["next"] == 6144
    (root / "controls").write_bytes(b"\x01" * 8000 + b"end")
    assert (await client.call("files.read", root="r", path="controls", offset=6144))["text"] == "end"
    (root / "binary").write_bytes(b"MZ\0\0")
    (root / "latin1").write_bytes(b"caf\xe9 au lait")
    for name in ("binary", "latin1"):
        assert await refused(client, "files.read", root="r", path=name) == "unsupported"
    assert (await client.call("files.read", root="r", path="a.txt", offset=99)) == {"text": "", "size": 5, "next": None}
    assert await refused(client, "files.read", root="r", path="missing") == "not_found"
    assert await refused(client, "files.read", root="r", path="sub") == "bad_request"


def test_confine_accepts_normal_paths(tmp_path: Path) -> None:
    (tmp_path / "x").mkdir()
    assert confine(tmp_path, "x") == (tmp_path / "x").resolve()
    assert confine(tmp_path, ".") == tmp_path.resolve()


# -- configuration and storage ------------------------------------------------------------------


@pytest.mark.parametrize(
    "raw",
    [
        {"port": "x"}, {"port": 70000}, {"lan_enabled": "yes"}, {"projects": [{"id": "p", "name": "P", "path": "relative"}]},
        {"apps": [{"id": "a", "name": "A", "command": "calc.exe"}]},
        {"apps": [{"id": "a", "name": "A", "command": ["x"], "icon": "skull"}]},
        {"apps": [{"id": "a", "name": "A", "command": ["x"], "color": "red"}]},
        {"apps": [{"id": "a", "name": "A", "command": ["x"], "run_as": "admin"}]},
        {"macros": [{"id": "m", "name": "M", "steps": [{"shell": "del"}]}]},
        {"macros": [{"id": "m", "name": "M", "steps": [{"delay": 99999}]}]},
        {"macros": [{"id": "m", "name": "M", "steps": [{"key": "a", "text": "b"}]}]},
    ],
)  # fmt: skip
def test_bad_configuration_is_refused(raw: dict[str, object]) -> None:
    with pytest.raises(ConfigError):
        parse(raw)


def test_configuration_round_trip(tmp_path: Path) -> None:
    store = ConfigStore(tmp_path)
    store.current.apps.append(App("a", "\u00c4pp", ["x.exe", "--y"]))
    store.current.macros.append(Macro("m", "M", [{"text": "hi"}]))
    (tmp_path / "p").mkdir()
    folder = store.add_folder("projects", str(tmp_path / "p"))
    assert store.add_folder("projects", str(tmp_path / "p")) is folder  # not twice
    assert ConfigStore(tmp_path).current == store.current
    assert "\u00c4pp" in store.path.read_text("utf-8")
    with pytest.raises(ConfigError):
        store.add_folder("projects", str(tmp_path / "missing"))


def test_vault(tmp_path: Path) -> None:
    vault = open_vault(tmp_path, None)
    sealed = vault.seal(b"secret", "a")
    assert vault.where == "file" and b"secret" not in sealed
    assert open_vault(tmp_path, None).open(sealed, "a") == b"secret"
    for blob, label in ((sealed, "b"), (sealed[:-1] + b"\0", "a"), (b"", "a")):
        with pytest.raises(VaultError):
            vault.open(blob, label)


@pytest.mark.skipif(os.name != "nt", reason="checks a Windows access list")
def test_private_files_are_private(tmp_path: Path) -> None:
    import win32api
    import win32security

    open_vault(tmp_path, None)
    acl = win32security.GetNamedSecurityInfo(
        str(tmp_path / "master.key"), win32security.SE_FILE_OBJECT, win32security.DACL_SECURITY_INFORMATION
    ).GetSecurityDescriptorDacl()
    names = {win32security.LookupAccountSid(None, acl.GetAce(i)[2])[0] for i in range(acl.GetAceCount())}
    assert win32api.GetUserName() in names and len(names) == 2


async def test_restart_keeps_identity_and_devices(service: Service, client: Client, platform: FakePlatform) -> None:
    second = Service(service.config_dir, platform=platform, adapters=[], backends=[])
    assert second.identity.fingerprint == service.identity.fingerprint
    device = second.devices.get(client.creds.device_id)
    assert device is not None and device.secret == client.creds.secret

"""Checks the packaged Windows app from its hidden start to its end.

    python tests/e2e/windows_app.py [--app FOLDER] [--prompt]

Shows no window, only the tray icon, and reads this computer without changing it.
Uses its own configuration and keyring entry and removes both. `--prompt` also sends
one tiny prompt to Claude Code, which costs quota.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path
from typing import Any

import keyring
import psutil
import win32gui
import win32process

from pocketos_companion.testclient import Client, Credentials

ROOT = Path(__file__).resolve().parents[2]
PROBE = """import ctypes, json, os, sys
b = ctypes.create_unicode_buffer(500)
ctypes.windll.kernel32.GetDllDirectoryW(500, b)
open(sys.argv[1], "w").write(json.dumps({"dll": b.value, "env": sorted(os.environ)}))"""


def check(name: str, good: Any, detail: object = "") -> None:
    print(f"{'PASS' if good else 'FAIL'}  {name}{f': {detail}' if detail != '' else ''}", flush=True)
    if not good:
        raise SystemExit(1)


def wait(test: Any, seconds: float) -> Any:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if result := test():
            return result
        time.sleep(0.25)
    return None


def visible_windows(pids: set[int]) -> list[str]:
    found: list[str] = []

    def look(handle: int, _: object) -> None:
        if win32gui.IsWindowVisible(handle) and win32process.GetWindowThreadProcessId(handle)[1] in pids:
            found.append(win32gui.GetWindowText(handle) or win32gui.GetClassName(handle))

    win32gui.EnumWindows(look, None)
    return found


async def use(port: int, cli: Any, probe: Path, prompt: bool) -> None:
    creds = Credentials(uuid.uuid4().hex, b"", b"")
    client = Client("127.0.0.1", port, creds, model="test client")
    cli("pair", "--open")
    await client.connect()

    async def compare(code: str) -> bool:
        asyncio.get_running_loop().run_in_executor(None, lambda: cli("pair", "--approve", code))
        return True

    await client.pair(compare)
    await client.close()
    client = Client("127.0.0.1", port, creds, model="test client")
    await client.connect()
    await client.authenticate()
    check("pair and sign in", "monitor.read" in client.caps)

    info = await client.call("pc.info")
    check("computer details", info["os"] == "windows" and info["ram_total"])
    await client.call("monitor.get")
    await asyncio.sleep(1)
    sample = await client.call("monitor.get")
    check("metrics", len([v for v in sample.values() if v is not None]) > 3, f"{len(sample)} fields")
    check("process list", (await client.call("monitor.processes", sort="ram", limit=5))["processes"])
    volume = await client.call("pc.volume")
    check("read the volume", 0 <= volume["level"] <= 100)
    check("window list", isinstance((await client.call("pc.windows"))["windows"], list))
    check("media state", "available" in await client.call("media.get"))
    cli("background", str(Path(__file__).resolve().parents[2] / "docs/screenshots/companion-window.png"))
    info = await client.call("pc.background", w=240, h=320)
    check("device background", len(await client.transfer(info)) == 240 * 320 * 2)
    agents = (await client.call("agent.list", timeout=60))["agents"]
    check("agents", len(agents) == 2, ", ".join(f"{a['name']} {a['version'] or a['reason']}" for a in agents))

    await client.call("pc.launch", id="probe")
    seen = json.loads(wait(lambda: probe.is_file() and probe.read_text(), 15) or "{}")
    left = [n for n in seen.get("env", ["nothing started"]) if n in ("TCL_LIBRARY", "TK_LIBRARY", "nothing started")]
    check("started apps get a clean environment", not left and not seen["dll"], left or "")

    if prompt:
        run = (await client.call("agent.start", agent="claude", project="p", text="Reply with only the word ready. Use no tools."))["run"]
        await client.call("agent.attach", run=run, **{"from": 1})
        text, state = "", ""
        async with asyncio.timeout(90):
            while state not in ("done", "failed", "cancelled"):
                e = await client.event("agent.event", 90)
                if e["run"] == run:
                    text += e.get("text") or "" if e["kind"] == "text" else ""
                    state = e.get("state", state) if e["kind"] == "state" else state
        check("a real prompt to Claude Code", state == "done" and "ready" in text.lower(), text.strip()[:60])
    await client.close()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--app", type=Path, default=ROOT / "build/windows-app/dist/PocketOS Companion")
    parser.add_argument("--prompt", action="store_true")
    args = parser.parse_args()
    window, console = args.app / "PocketOS Companion.exe", args.app / "pocketos-companion.exe"
    entry = f"PocketOS test {uuid.uuid4().hex[:8]}"
    env = os.environ | {"POCKETOS_KEYRING_SERVICE": entry, "POCKETOS_FORBID_POWER": "1"}
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as temp:
        folder, project, probe = Path(temp) / "config", Path(temp) / "project", Path(temp) / "probe.json"
        folder.mkdir()
        project.mkdir()
        python = Path(sys.executable).with_name("pythonw.exe")
        (folder / "config.json").write_text(json.dumps({
            "name": "Test PC", "port": port, "dry_run_power": True,
            "projects": [{"id": "p", "name": "project", "path": str(project)}],
            "apps": [{"id": "probe", "name": "Probe", "command": [str(python), "-c", PROBE, str(probe)]}],
        }))  # fmt: skip

        def cli(*a: str) -> str:
            done = subprocess.run([console, "--config-dir", folder, *a], env=env, capture_output=True, text=True, timeout=60)
            return done.stdout + done.stderr

        def running() -> list[psutil.Process]:
            return [p for p in psutil.process_iter(["exe"]) if p.info["exe"] and Path(p.info["exe"]).parent == args.app]

        start = [window, "--config-dir", folder, "gui", "--background"]
        app = subprocess.Popen(start, env=env)
        try:
            began = time.monotonic()
            status = wait(lambda: t if "Master key" in (t := cli("status")) else None, 40)
            check("hidden start also starts the service", status, f"{time.monotonic() - began:.0f} s")
            check("secrets are in the system's keyring", "Master key: keyring" in status)
            check("a second start leaves the first alone", subprocess.run(start, env=env, timeout=30).returncode == 0 and app.poll() is None)
            # The window opens itself when there is no tray icon, so this proves the icon too.
            seen = visible_windows({p.pid for p in running()})
            check("only the tray icon shows", len(running()) >= 2 and not seen, ", ".join(seen))
            asyncio.run(use(port, cli, probe, args.prompt))
            cli("quit")
            check("quit ends every process", wait(lambda: not running(), 5) and app.poll() == 0)
        finally:
            cli("quit")
            if app.poll() is None:
                app.kill()
            if keyring.get_password(entry, "master-key") is not None:
                keyring.delete_password(entry, "master-key")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

"""Installs, upgrades and uninstalls the Windows app, silently and in a folder under build/.

    python tests/e2e/windows_installer.py

Refuses to run when the app is really installed. Uses its own configuration.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import time
import winreg
from pathlib import Path

import psutil
from windows_app import ROOT, check, wait

APP = ROOT / "build/install-test"
UNINSTALL = r"Software\Microsoft\Windows\CurrentVersion\Uninstall\{6D3F0C52-8B7E-4E0B-9C1B-2F5E7A41C9D4}_is1"
RUN = r"Software\Microsoft\Windows\CurrentVersion\Run"
SHORTCUT = Path(os.environ["APPDATA"]) / "Microsoft/Windows/Start Menu/Programs/PocketOS Companion.lnk"


def registry(key: str, name: str) -> str | None:
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
            return str(winreg.QueryValueEx(k, name)[0])
    except OSError:
        return None


def running() -> list[psutil.Process]:
    return [p for p in psutil.process_iter(["exe"]) if p.info["exe"] and Path(p.info["exe"]).parent == APP]


def main() -> int:
    if registry(UNINSTALL, "UninstallString") or registry(RUN, "PocketOS Companion"):
        print("PocketOS Companion is installed on this account. This test would change it.")
        return 2
    setup = max((ROOT / "build/windows-app").glob("PocketOS-Companion-Setup-*.exe"), key=lambda f: f.stat().st_mtime)
    shutil.rmtree(APP, ignore_errors=True)
    config = Path(tempfile.mkdtemp())
    (config / "config.json").write_text('{"name": "Test PC", "port": 47913, "dry_run_power": true}')
    env = os.environ | {"POCKETOS_CONFIG_DIR": str(config), "POCKETOS_KEYRING_SERVICE": "off", "POCKETOS_FORBID_POWER": "1"}
    quiet = ["/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"]
    log = ROOT / "build/install-test.log"

    def install(*more: str) -> int:
        return subprocess.run([setup, *quiet, f"/DIR={APP}", f"/LOG={log}", *more], env=env, timeout=120).returncode

    def start() -> bool:
        subprocess.Popen([APP / "PocketOS Companion.exe", "gui", "--background"], env=env)
        ask = [APP / "pocketos-companion.exe", "status"]
        return bool(wait(lambda: subprocess.run(ask, env=env, capture_output=True, timeout=30).returncode == 0, 40))

    try:
        began = time.monotonic()
        check("install", install("/TASKS=autostart") == 0, f"{time.monotonic() - began:.0f} s")
        check("programs, licences and Start menu entry", (APP / "licenses/README.txt").is_file() and SHORTCUT.is_file())
        check("nothing started by itself", not running())
        line = registry(RUN, "PocketOS Companion") or ""
        check("starts at sign-in, hidden", str(APP / "PocketOS Companion.exe") in line and line.endswith("gui --background"))
        check("the installed app runs", start())
        check("upgrade while it runs", install() == 0 and not running())
        check("the upgraded app runs", start())
        check("the upgrade keeps start at sign-in on", registry(RUN, "PocketOS Companion"))
        subprocess.run([APP / "pocketos-companion.exe", "autostart", "off"], env=env, capture_output=True, timeout=30)
        check("an upgrade does not turn it on again", install() == 0 and not registry(RUN, "PocketOS Companion"))
        check("the app runs once more", start())
        uninstaller = str(registry(UNINSTALL, "UninstallString")).strip('"')
        subprocess.run([uninstaller, *quiet], env=env, timeout=120, check=True)
        check("uninstall while it runs", wait(lambda: not APP.exists() and not registry(UNINSTALL, "UninstallString"), 30) and not running())
        check("no sign-in entry or shortcut is left", not registry(RUN, "PocketOS Companion") and not SHORTCUT.exists())
        check("settings are kept", (config / "config.json").is_file())
    finally:
        if (APP / "unins000.exe").is_file():  # a check failed on the way
            subprocess.run([APP / "unins000.exe", *quiet], env=env, timeout=120)
        for p in running():
            p.kill()
        shutil.rmtree(config, ignore_errors=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

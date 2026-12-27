"""Build the companion as a Windows program and its installer.

    python scripts/build_windows_app.py [--no-installer]

Needs `pip install -r packaging/requirements.txt`, and Inno Setup 7 in
build/tools/innosetup, on PATH, or named by the variable ISCC.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

from app_notices import write_notices

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "build/windows-app"
APP = WORK / "dist/PocketOS Companion"
VERSION = """VSVersionInfo(
  ffi=FixedFileInfo(filevers={numbers}, prodvers={numbers}, mask=0x3f, flags=0, OS=0x40004, fileType=1, subtype=0),
  kids=[
    StringFileInfo([StringTable('040904B0', [
      StringStruct('FileDescription', '{description}'), StringStruct('ProductName', 'PocketOS Companion'),
      StringStruct('CompanyName', 'PocketOS'), StringStruct('FileVersion', '{version}'), StringStruct('ProductVersion', '{version}')])]),
    VarFileInfo([VarStruct('Translation', [1033, 1200])])
  ])
"""


def find_iscc() -> str | None:
    local = ROOT / "build/tools/innosetup/ISCC.exe"
    return os.environ.get("ISCC") or (str(local) if local.is_file() else shutil.which("iscc"))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--no-installer", action="store_true")
    args = parser.parse_args()
    if sys.platform != "win32":
        print("This builds a Windows program and runs on Windows only.", file=sys.stderr)
        return 1
    iscc = None if args.no_installer else find_iscc()
    if not args.no_installer and not iscc:
        print("Inno Setup was not found. See packaging/windows/README.md.", file=sys.stderr)
        return 1

    from pocketos_companion import __version__
    from pocketos_companion.gui import _icon

    WORK.mkdir(parents=True, exist_ok=True)
    _icon(4).save(WORK / "companion.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
    numbers = tuple(int(n) for n in (__version__.split(".") + ["0"] * 4)[:4])
    for stem, description in (("window", "PocketOS Companion"), ("console", "PocketOS Companion command line")):
        (WORK / f"{stem}.version").write_text(VERSION.format(numbers=numbers, version=__version__, description=description), "utf-8")
    subprocess.run(
        [sys.executable, "-m", "PyInstaller", "--noconfirm", "--log-level", "WARN",
         "--distpath", WORK / "dist", "--workpath", WORK / "work", ROOT / "packaging/windows/companion.spec"],
        cwd=WORK, env=os.environ | {"POCKETOS_PACKAGE_WORK": str(WORK)}, check=True,
    )  # fmt: skip
    foreign = [f.name for f in APP.rglob("claude*.exe")]
    if foreign:
        print(f"The package contains {foreign}, which may not be passed on.", file=sys.stderr)
        return 1
    for check in (["--version"], ["--config-dir", str(WORK / "none"), "status"]):  # the second one must fail politely
        done = subprocess.run([APP / "pocketos-companion.exe", *check], capture_output=True, text=True, timeout=60)
        if done.stdout.strip() != __version__ and "not running" not in done.stderr:
            print(f"The program does not work:\n{done.stdout}{done.stderr}", file=sys.stderr)
            return 1
    missing = write_notices(APP / "licenses")
    if missing:
        print("No licence text found for:", ", ".join(missing))
    size = sum(f.stat().st_size for f in APP.rglob("*") if f.is_file())
    print(f"Program: {APP} ({size / 1e6:.0f} MB)")
    if iscc:
        subprocess.run(
            [iscc, "/Q", f"/DAppVersion={__version__}", f"/DSource={APP}", f"/DOutput={WORK}", f"/DIcon={WORK / 'companion.ico'}",
             str(ROOT / "packaging/windows/installer.iss")], check=True,
        )  # fmt: skip
        setup = WORK / f"PocketOS-Companion-Setup-{__version__}.exe"
        print(f"Installer: {setup} ({setup.stat().st_size / 1e6:.0f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

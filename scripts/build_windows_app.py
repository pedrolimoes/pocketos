"""Build the companion as a Windows program and its installer.

    python scripts/build_windows_app.py [--no-installer]

Needs `pip install -r packaging/windows/requirements.txt`, and Inno Setup 7 in
build/tools/innosetup, on PATH, or named by the variable ISCC.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from importlib import metadata
from pathlib import Path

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


def bundled(name: str) -> set[str]:
    """The distribution and everything it needs on this system."""
    from packaging.requirements import Requirement
    from packaging.utils import canonicalize_name

    found, todo = set(), [name]
    while todo:
        current = canonicalize_name(todo.pop())
        if current in found:
            continue
        try:
            needs = metadata.requires(current) or []
        except metadata.PackageNotFoundError:
            continue
        found.add(current)
        todo += [r.name for r in map(Requirement, needs) if r.marker is None or r.marker.evaluate({"extra": ""})]
    return found - {name}


def write_notices(folder: Path) -> list[str]:
    """Copies the licences of everything in the package. Returns the packages without one."""
    folder.mkdir(parents=True, exist_ok=True)
    lines, missing = ["PocketOS Companion contains these packages:\n"], []
    for name in sorted(bundled("pocketos-companion")):
        dist = metadata.distribution(name)
        info = dist.metadata
        classifiers = [c.rsplit(":: ", 1)[-1] for c in info.get_all("Classifier") or [] if c.startswith("License")]
        stated = info.get("License-Expression") or ", ".join(classifiers) or (info.get("License") or "").split("\n")[0]
        lines.append(f"{info['Name']} {dist.version}: {stated or 'not stated, see its files'}")
        texts = [
            f for f in dist.files or []
            if any(w in f.name.lower() for w in ("licen", "copying", "notice")) and f.suffix.lower() not in (".py", ".pyc")
        ]  # fmt: skip
        for i, f in enumerate(texts):
            target = folder / f"{info['Name']}{'' if i == 0 else f'-{i}'}.txt"
            target.write_bytes(Path(str(dist.locate_file(f))).read_bytes())
        if name == "nvidia-ml-py":  # its licence is only in the header of its module
            source = Path(str(dist.locate_file("pynvml.py"))).read_text("utf-8")
            (folder / f"{info['Name']}.txt").write_text(source.split("#####")[1], "utf-8")
        elif not texts:
            missing.append(f"{info['Name']} ({stated or 'not stated'})")
    lines.append(
        "\npystray is free software under the LGPL. Its source is at https://github.com/moses-palmer/pystray, and"
        "\nscripts/build_windows_app.py in the PocketOS source builds this program with a changed version of it."
    )
    lines.append(f"\nPython {sys.version.split()[0]}: PSF-2.0, with Tcl/Tk, OpenSSL and other libraries under their own licences")
    python = next((p for p in (Path(sys.base_prefix) / "LICENSE.txt", Path(sys.base_prefix) / "LICENSE") if p.is_file()), None)
    if python:
        (folder / "Python.txt").write_bytes(python.read_bytes())
    else:
        missing.append("Python")
    (folder / "README.txt").write_text("\n".join(lines) + "\n", "utf-8")
    return missing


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
    _icon().resize((256, 256)).save(WORK / "companion.ico", sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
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

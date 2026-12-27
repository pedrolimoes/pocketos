"""Build the companion as a Mac app and its disk image. Runs on a Mac only.

    python scripts/build_mac_app.py [--no-image]

Needs `pip install -r packaging/requirements.txt`. The app is for the kind of
processor it is built on. It is signed for this computer only, not by a developer
known to Apple, and nothing is published.
"""

from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
from pathlib import Path

from app_notices import write_notices

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "build/mac-app"
APP = WORK / "dist/PocketOS Companion.app"


def make_image(target: Path) -> None:
    """A disk image that shows the app next to a link to Applications."""
    folder = WORK / "image"
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir()
    subprocess.run(["ditto", APP, folder / APP.name], check=True)  # keeps links and the signature
    (folder / "Applications").symlink_to("/Applications")
    target.unlink(missing_ok=True)
    subprocess.run(
        ["hdiutil", "create", "-quiet", "-volname", "PocketOS Companion", "-srcfolder", folder, "-format", "UDZO", target], check=True
    )
    shutil.rmtree(folder)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--no-image", action="store_true")
    args = parser.parse_args()
    if sys.platform != "darwin":
        print("This builds a Mac app and runs on a Mac only.", file=sys.stderr)
        return 1

    from pocketos_companion import __version__
    from pocketos_companion.gui import _icon

    WORK.mkdir(parents=True, exist_ok=True)
    _icon(16).save(WORK / "companion.icns")
    shutil.rmtree(WORK / "licenses", ignore_errors=True)
    missing = write_notices(WORK / "licenses")
    if missing:
        print("No licence text found for:", ", ".join(missing))
    subprocess.run(
        [sys.executable, "-m", "PyInstaller", "--noconfirm", "--log-level", "WARN",
         "--distpath", WORK / "dist", "--workpath", WORK / "work", ROOT / "packaging/macos/companion.spec"],
        cwd=WORK, env=os.environ | {"POCKETOS_PACKAGE_WORK": str(WORK), "POCKETOS_PACKAGE_VERSION": __version__}, check=True,
    )  # fmt: skip
    foreign = [f.name for f in APP.rglob("claude*") if f.is_file() and f.suffix in ("", ".exe")]
    if foreign:
        print(f"The package contains {foreign}, which may not be passed on.", file=sys.stderr)
        return 1
    for check in (["--version"], ["--config-dir", str(WORK / "none"), "status"]):  # the second one must fail politely
        done = subprocess.run([APP / "Contents/MacOS/pocketos-companion", *check], capture_output=True, text=True, timeout=60)
        if done.stdout.strip() != __version__ and "not running" not in done.stderr:
            print(f"The program does not work:\n{done.stdout}{done.stderr}", file=sys.stderr)
            return 1
    size = sum(f.stat().st_size for f in APP.rglob("*") if f.is_file() and not f.is_symlink())
    print(f"App: {APP} ({size / 1e6:.0f} MB)")
    if not args.no_image:
        image = WORK / f"PocketOS-Companion-{__version__}-{platform.machine()}.dmg"
        make_image(image)
        print(f"Disk image: {image} ({image.stat().st_size / 1e6:.0f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

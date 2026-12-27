"""Checks the packaged Mac app from its hidden start to its end.

    python tests/e2e/mac_app.py [--app APP] [--prompt]

Shows no window, only the menu bar icon, and reads this computer without changing it.
macOS may ask whether the terminal may control "System Events"; either answer is fine.
Uses its own configuration and Keychain entry and removes both. `--prompt` also sends
one tiny prompt to Claude Code, which costs quota.
"""

from __future__ import annotations

import argparse
import plistlib
import subprocess
import sys
from pathlib import Path

import Quartz
from packaged import ROOT, check, run_app


def visible_windows(pids: set[int]) -> list[str]:
    shown = Quartz.CGWindowListCopyWindowInfo(
        Quartz.kCGWindowListOptionOnScreenOnly | Quartz.kCGWindowListExcludeDesktopElements, Quartz.kCGNullWindowID
    )
    # Layer 0 is where ordinary windows are; the menu bar icon is on another one.
    return [str(w.get("kCGWindowName") or "a window") for w in shown if w["kCGWindowOwnerPID"] in pids and w["kCGWindowLayer"] == 0]


def forget(entry: str) -> None:
    # The system's own tool: this Python would have to ask for access to the app's entry.
    subprocess.run(["security", "delete-generic-password", "-s", entry], capture_output=True, check=False)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--app", type=Path, default=ROOT / "build/mac-app/dist/PocketOS Companion.app")
    parser.add_argument("--prompt", action="store_true")
    args = parser.parse_args()
    info = plistlib.loads((args.app / "Contents/Info.plist").read_bytes())
    check("the app opens its window program", info["CFBundleExecutable"] == "PocketOS Companion" and not info["LSBackgroundOnly"])
    signed = subprocess.run(["codesign", "--verify", "--deep", "--strict", args.app], capture_output=True, text=True)
    check("the app is complete and unchanged since it was built", signed.returncode == 0, signed.stderr.strip())
    programs = args.app / "Contents/MacOS"
    window, console = programs / "PocketOS Companion", programs / "pocketos-companion"
    run_app("macos", window, console, Path(sys.executable), visible_windows, forget, args.prompt)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

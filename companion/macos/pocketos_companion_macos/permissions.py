"""What only the user can allow, in System Settings under Privacy & Security."""

from __future__ import annotations

import subprocess

try:
    import Quartz
except ImportError:
    Quartz = None

PANES = {"control": "Privacy_Accessibility", "screen": "Privacy_ScreenCapture"}


def state() -> dict[str, bool]:
    """Whether each one is allowed. Asks nothing."""
    if Quartz is None:
        return {}
    return {
        "control": bool(Quartz.CGPreflightPostEventAccess()),
        "screen": bool(Quartz.CGPreflightScreenCaptureAccess()),
    }


def ask(which: str) -> None:
    """Puts the app on the system's list and opens that list. Turning it on stays with the user."""
    request = {"control": Quartz.CGRequestPostEventAccess, "screen": Quartz.CGRequestScreenCaptureAccess}[which]
    request()
    subprocess.Popen(["open", f"x-apple.systempreferences:com.apple.preference.security?{PANES[which]}"])

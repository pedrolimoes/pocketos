"""Capabilities and the defaults a freshly paired device gets."""

from __future__ import annotations

DEFAULTS: dict[str, bool] = {
    "monitor.read": True,
    "media.control": True,
    "apps.launch": True,
    "agent.use": True,
    "agent.approve": False,
    "input.control": False,
    "power.control": False,
    "clipboard.sync": False,
    "screen.capture": False,
    "files.read": False,
    "macros.run": False,
}
ALL = tuple(DEFAULTS)
DESCRIPTIONS: dict[str, str] = {
    "monitor.read": "See system metrics",
    "media.control": "Control media and volume",
    "apps.launch": "Launch approved apps, switch windows",
    "agent.use": "Use coding agents and the assistant",
    "agent.approve": "Approve what agents ask to do",
    "input.control": "Mouse and keyboard",
    "power.control": "Lock, sleep, restart, shut down",
    "clipboard.sync": "Read and write the clipboard",
    "screen.capture": "See the screen",
    "files.read": "Read files in approved folders",
    "macros.run": "Run your macros",
}


def default_caps() -> set[str]:
    return {c for c, on in DEFAULTS.items() if on}


def ordered(caps: set[str] | frozenset[str]) -> list[str]:
    return [c for c in ALL if c in caps]

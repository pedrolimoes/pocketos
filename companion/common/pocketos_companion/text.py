"""Cleaning and clipping of text that ends up on the device."""

from __future__ import annotations

import json
import re
import unicodedata

# CSI, OSC/DCS/PM/APC strings, two-character escapes.
_ANSI = re.compile(
    r"\x1b\[[0-?]*[ -/]*[@-~]"
    r"|\x1b[\]PX^_].*?(?:\x07|\x1b\\)"
    r"|\x1b[ -/]*[0-Z\\^-~]"
    r"|\x9b[0-?]*[ -/]*[@-~]",
    re.DOTALL,
)
_PARTIAL = re.compile(r"(?:\x1b\[[0-?]*[ -/]*|\x1b[\]PX^_][^\x07]*|\x1b[ -/]*|\x9b[0-?]*[ -/]*)\Z", re.DOTALL)
_MAX_PARTIAL = 512
# Invisible direction controls can make a command read differently from what runs.
_BIDI = set("\u200e\u200f\u202a\u202b\u202c\u202d\u202e\u2066\u2067\u2068\u2069")


def _is_control(ch: str) -> bool:
    if ch in "\n\t":
        return False
    return unicodedata.category(ch) in ("Cc", "Cs") or ch in _BIDI


def _drop_controls(s: str) -> str:
    return "".join(ch for ch in s if not _is_control(ch))


def clean(s: str) -> str:
    """Remove ANSI sequences and control characters; keep newlines and tabs."""
    s = _ANSI.sub("", s)
    return _drop_controls(s.replace("\r\n", "\n"))


def one_line(s: str, limit: int = 200) -> str:
    return clip(" ".join(clean(s).split()), limit)


def visible(s: str) -> str:
    """Show control characters as escapes instead of hiding them.

    Used for approvals, where the text on screen must be what will run.
    """
    return "".join(f"\\u{ord(ch):04x}" if _is_control(ch) else ch for ch in s.replace("\r\n", "\n"))


class StreamCleaner:
    """`clean` for text that arrives in pieces; an escape may be split between them."""

    def __init__(self) -> None:
        self._tail = ""

    def feed(self, s: str) -> str:
        s = self._tail + s
        self._tail = ""
        s = _ANSI.sub("", s)
        m = _PARTIAL.search(s)
        if m and len(s) - m.start() <= _MAX_PARTIAL:
            self._tail = s[m.start() :]
            s = s[: m.start()]
        return _drop_controls(s)


def json_len(s: str) -> int:
    """Encoded size inside a JSON string, quotes excluded."""
    return len(json.dumps(s, ensure_ascii=False).encode("utf-8", "replace")) - 2


def cut_json(s: str, limit: int) -> int:
    """Longest prefix length whose JSON encoding fits in `limit` bytes."""
    if len(s) * 6 <= limit or json_len(s) <= limit:
        return len(s)
    lo, hi = 0, min(len(s), limit)
    while lo < hi:
        mid = (lo + hi + 1) // 2
        if json_len(s[:mid]) <= limit:
            lo = mid
        else:
            hi = mid - 1
    return lo


def clip(s: str, limit: int) -> str:
    """Clip to `limit` encoded bytes, marking the cut."""
    if json_len(s) <= limit:
        return s
    return s[: cut_json(s, max(0, limit - 3))].rstrip() + "\u2026"


def utf8_prefix(data: str, limit: int) -> str:
    """Clip to `limit` UTF-8 bytes on a character boundary."""
    raw = data.encode("utf-8", "replace")
    return data if len(raw) <= limit else raw[:limit].decode("utf-8", "ignore")

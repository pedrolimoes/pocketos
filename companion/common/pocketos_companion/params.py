"""Validation of request parameters. Everything a device sends goes through here."""

from __future__ import annotations

import math
import re
from collections.abc import Collection
from typing import Any

from .errors import RpcError

_ID = re.compile(r"[A-Za-z0-9_.:\-]{1,64}")
_MISSING: Any = object()


def _bad(name: str, why: str) -> RpcError:
    return RpcError("bad_request", f"{name}: {why}")


class Params:
    def __init__(self, raw: dict[str, Any]) -> None:
        self._raw = raw

    def _get(self, name: str, default: Any) -> Any:
        value = self._raw.get(name)
        if value is None:
            if default is _MISSING:
                raise _bad(name, "missing")
            return default
        return value

    def has(self, name: str) -> bool:
        return self._raw.get(name) is not None

    def integer(self, name: str, lo: int, hi: int, default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if isinstance(value, bool) or not isinstance(value, int):
            raise _bad(name, "expected an integer")
        if not lo <= value <= hi:
            raise _bad(name, f"must be {lo} to {hi}")
        return value

    def number(self, name: str, default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise _bad(name, "expected a number")
        # Python integers are unbounded and may not convert to float at all.
        if abs(value) > 1e9 or not math.isfinite(value):
            raise _bad(name, "out of range")
        return float(value)

    def boolean(self, name: str, default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if not isinstance(value, bool):
            raise _bad(name, "expected true or false")
        return value

    def text(self, name: str, max_bytes: int, *, empty: bool = False, default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if not isinstance(value, str):
            raise _bad(name, "expected text")
        try:
            size = len(value.encode("utf-8"))
        except UnicodeEncodeError:
            raise _bad(name, "not valid Unicode") from None
        if size > max_bytes:
            raise _bad(name, f"longer than {max_bytes} bytes")
        if not value.strip() and not empty:
            raise _bad(name, "empty")
        return value

    def ident(self, name: str, default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if not isinstance(value, str) or not _ID.fullmatch(value):
            raise _bad(name, "not a valid id")
        return value

    def choice(self, name: str, options: Collection[str], default: Any = _MISSING) -> Any:
        value = self._get(name, default)
        if value is default:
            return value
        if not isinstance(value, str) or value not in options:
            raise _bad(name, "expected one of " + ", ".join(options))
        return value

    def choices(self, name: str, options: Collection[str]) -> list[str]:
        value = self._get(name, [])
        if not isinstance(value, list) or len(value) > len(options):
            raise _bad(name, "expected a list")
        for item in value:
            if not isinstance(item, str) or item not in options:
                raise _bad(name, "expected values from " + ", ".join(options))
        return list(dict.fromkeys(value))

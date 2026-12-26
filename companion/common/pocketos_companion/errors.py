"""Errors that map directly onto protocol error codes."""

from __future__ import annotations

ERROR_CODES = frozenset(
    {
        "bad_request",
        "unknown_method",
        "denied",
        "rate_limited",
        "not_found",
        "unsupported",
        "unavailable",
        "confirm_required",
        "busy",
        "internal",
    }
)


class RpcError(Exception):
    """A failure that is safe to report to the device as is."""

    def __init__(self, code: str, msg: str) -> None:
        assert code in ERROR_CODES, code
        super().__init__(msg)
        self.code = code
        self.msg = msg


class LinkError(Exception):
    """A protocol violation: the connection must close, optionally after a `bye`."""

    def __init__(self, reason: str, bye: str | None = None) -> None:
        super().__init__(reason)
        self.bye = bye

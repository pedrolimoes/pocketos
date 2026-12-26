"""Master volume through Core Audio."""

from __future__ import annotations

import sys

from pocketos_companion.errors import RpcError

# comtypes initializes COM on the thread that imports it, by default single-threaded.
# There, the media calls of an asyncio loop would never complete.
sys.coinit_flags = 0  # type: ignore[attr-defined]  # COINIT_MULTITHREADED

import comtypes  # noqa: E402


def volume(level: int | None, muted: bool | None) -> tuple[int, bool]:
    # Worker threads have no COM apartment of their own.
    comtypes.CoInitializeEx(comtypes.COINIT_MULTITHREADED)
    try:
        return _volume(level, muted)
    finally:
        comtypes.CoUninitialize()


def _volume(level: int | None, muted: bool | None) -> tuple[int, bool]:
    from pycaw.pycaw import AudioUtilities

    try:
        endpoint = AudioUtilities.GetSpeakers().EndpointVolume
    except (comtypes.COMError, AttributeError) as e:
        raise RpcError("unavailable", "no audio output device") from e
    if level is not None:
        endpoint.SetMasterVolumeLevelScalar(level / 100, None)
    if muted is not None:
        endpoint.SetMute(muted, None)
    return round(endpoint.GetMasterVolumeLevelScalar() * 100), bool(endpoint.GetMute())

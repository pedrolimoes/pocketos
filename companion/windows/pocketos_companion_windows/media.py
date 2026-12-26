"""Playback state and control through the system media transport controls."""

from __future__ import annotations

import datetime as dt
import hashlib

from pocketos_companion.errors import RpcError
from pocketos_companion.platform_api import MediaState
from winrt.windows.media import MediaPlaybackAutoRepeatMode as Repeat
from winrt.windows.media.control import (
    GlobalSystemMediaTransportControlsSession as Session,
)
from winrt.windows.media.control import (
    GlobalSystemMediaTransportControlsSessionManager as Manager,
)
from winrt.windows.media.control import (
    GlobalSystemMediaTransportControlsSessionPlaybackStatus as Status,
)
from winrt.windows.storage.streams import Buffer, DataReader, InputStreamOptions

_MAX_ART = 8_000_000
_CACHE = 4


def _app_name(aumid: str) -> str | None:
    """`Spotify.exe` -> `Spotify`, `Vendor.App_hash!App` -> `App`."""
    if not aumid:
        return None
    name = aumid.replace("/", "\\").rsplit("\\", 1)[-1]
    if "!" in name:
        name = name.split("!")[0].split("_")[0].rsplit(".", 1)[-1]
    return name[:-4] if name.lower().endswith(".exe") else name


class Media:
    def __init__(self) -> None:
        self._manager: Manager | None = None
        self._art: dict[str, bytes] = {}
        self._art_for: tuple[object, ...] | None = None
        self._art_id: str | None = None

    async def _session(self) -> Session | None:
        if self._manager is None:
            self._manager = await Manager.request_async()
        return self._manager.get_current_session()

    async def _read_art(self, properties: object) -> str | None:
        reference = properties.thumbnail  # type: ignore[attr-defined]
        if reference is None:
            return None
        stream = await reference.open_read_async()
        try:
            size = stream.size
            if not 0 < size <= _MAX_ART:
                return None
            buffer = await stream.read_async(Buffer(size), size, InputStreamOptions.NONE)
            data = bytearray(buffer.length)
            DataReader.from_buffer(buffer).read_bytes(data)
        finally:
            stream.close()
        art_id = hashlib.sha256(data).hexdigest()[:16]
        self._art[art_id] = bytes(data)
        while len(self._art) > _CACHE:
            self._art.pop(next(iter(self._art)))
        return art_id

    async def state(self) -> MediaState:
        session = await self._session()
        if session is None:
            return MediaState()
        try:
            info = session.get_playback_info()
            timeline = session.get_timeline_properties()
            props = await session.try_get_media_properties_async()
        except OSError:
            return MediaState()  # the player went away while we asked
        playing = info.playback_status == Status.PLAYING
        track = (session.source_app_user_model_id, props.title, props.artist, props.album_title)
        if track != self._art_for or self._art_id is None:
            # Players often publish the cover a moment after the title.
            try:
                self._art_id = await self._read_art(props)
            except OSError:
                self._art_id = None
            self._art_for = track
        duration = (timeline.end_time - timeline.start_time).total_seconds()
        position: float | None = None
        if duration > 0:
            position = (timeline.position - timeline.start_time).total_seconds()
            if playing:
                age = (dt.datetime.now(dt.UTC) - timeline.last_updated_time).total_seconds()
                if 0 < age < 86400:
                    position += age * (info.playback_rate or 1.0)
            position = round(min(max(position, 0.0), duration), 1)
        c = info.controls
        return MediaState(
            available=True,
            title=props.title or None,
            artist=props.artist or None,
            album=props.album_title or None,
            app=_app_name(session.source_app_user_model_id),
            playing=playing,
            position=position,
            duration=round(duration, 1) if duration > 0 else None,
            art_id=self._art_id,
            can={
                "play": c.is_play_enabled,
                "pause": c.is_pause_enabled,
                "toggle": c.is_play_pause_toggle_enabled or c.is_play_enabled or c.is_pause_enabled,
                "next": c.is_next_enabled,
                "prev": c.is_previous_enabled,
                "shuffle": c.is_shuffle_enabled,
                "repeat": c.is_repeat_enabled,
            },
        )

    def art(self, art_id: str) -> bytes | None:
        return self._art.get(art_id)

    async def command(self, cmd: str) -> None:
        session = await self._session()
        if session is None:
            raise RpcError("unavailable", "nothing is playing")
        info = session.get_playback_info()
        if cmd == "toggle":
            ok = await session.try_toggle_play_pause_async()
        elif cmd == "play":
            ok = await session.try_play_async()
        elif cmd == "pause":
            ok = await session.try_pause_async()
        elif cmd == "next":
            ok = await session.try_skip_next_async()
        elif cmd == "prev":
            ok = await session.try_skip_previous_async()
        elif cmd == "shuffle":
            ok = await session.try_change_shuffle_active_async(not info.is_shuffle_active)
        else:
            order = [Repeat.NONE, Repeat.LIST, Repeat.TRACK]
            now = info.auto_repeat_mode if info.auto_repeat_mode is not None else Repeat.NONE
            ok = await session.try_change_auto_repeat_mode_async(order[(order.index(now) + 1) % 3])
        if not ok:
            raise RpcError("unavailable", "the player refused the command")

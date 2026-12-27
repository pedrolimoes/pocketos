"""Methods a device can call: name, required capability, handler."""

from __future__ import annotations

import asyncio
import contextlib
from collections.abc import Awaitable, Callable
from dataclasses import dataclass
from typing import TYPE_CHECKING, Any

from .agents.base import clip_history
from .config import MEDIA_COMMANDS, MODIFIERS
from .control import POWER_ACTIONS
from .errors import RpcError
from .images import BACKGROUND, cover, fit, fit_encoded
from .media_watch import payload
from .outbox import Cursor
from .params import Params
from .platform_api import BUTTONS, NAMED_KEYS
from .text import clip, one_line, utf8_prefix

if TYPE_CHECKING:
    from .session import Session

MAX_PROMPT = 8000
MAX_CLIPBOARD = 4096


@dataclass
class Reply:
    """A result plus something to do once it is on its way."""

    result: dict[str, Any]
    after: Callable[[], None] | None = None


Handler = Callable[["Session", Params], Awaitable["dict[str, Any] | Reply"]]


@dataclass(frozen=True)
class Method:
    cap: str | None
    handler: Handler
    inline: bool = False


METHODS: dict[str, Method] = {}


def method(name: str, cap: str | None, *, inline: bool = False) -> Callable[[Handler], Handler]:
    def register(handler: Handler) -> Handler:
        METHODS[name] = Method(cap, handler, inline)
        return handler

    return register


# -- computer -----------------------------------------------------------------


@method("pc.info", None)
async def pc_info(s: Session, p: Params) -> dict[str, Any]:
    return await asyncio.to_thread(s.service.info)


@method("pc.apps", "apps.launch")
async def pc_apps(s: Session, p: Params) -> dict[str, Any]:
    return {"apps": s.service.launcher.apps()}


@method("pc.launch", "apps.launch")
async def pc_launch(s: Session, p: Params) -> dict[str, Any]:
    await s.service.launcher.launch(s.device_id, p.ident("id"))
    return {}


@method("pc.windows", "apps.launch")
async def pc_windows(s: Session, p: Params) -> dict[str, Any]:
    windows = await asyncio.to_thread(s.service.platform.windows)
    return {
        "windows": [
            {"id": w.id, "title": one_line(w.title, 200), "app": one_line(w.app, 60), "active": w.active}
            for w in windows[:24]
        ]
    }


@method("pc.focus", "apps.launch")
async def pc_focus(s: Session, p: Params) -> dict[str, Any]:
    await asyncio.to_thread(s.service.platform.focus, p.ident("id"))
    return {}


@method("pc.volume", "media.control")
async def pc_volume(s: Session, p: Params) -> dict[str, Any]:
    level, muted = p.integer("level", 0, 100, None), p.boolean("muted", None)
    level, muted = await asyncio.to_thread(s.service.platform.volume, level, muted)
    return {"level": level, "muted": muted}


@method("pc.power", "power.control")
async def pc_power(s: Session, p: Params) -> dict[str, Any]:
    return await s.service.power.request(s.device_id, p.choice("action", POWER_ACTIONS))


@method("pc.power_confirm", "power.control")
async def pc_power_confirm(s: Session, p: Params) -> dict[str, Any]:
    return await s.service.power.confirm(s.device_id, p.ident("confirm"))


@method("pc.clipboard_get", "clipboard.sync")
async def pc_clipboard_get(s: Session, p: Params) -> dict[str, Any]:
    text = await asyncio.to_thread(s.service.platform.clipboard_get)
    s.service.audit.write("clipboard.read", device=s.device_id)
    # Escaping can triple the size of the few characters JSON treats specially.
    return {"text": clip(utf8_prefix(text, MAX_CLIPBOARD), 14000)}


@method("pc.clipboard_set", "clipboard.sync")
async def pc_clipboard_set(s: Session, p: Params) -> dict[str, Any]:
    text = p.text("text", MAX_CLIPBOARD, empty=True)
    if "\0" in text:
        raise RpcError("bad_request", "text: contains a null character")
    await asyncio.to_thread(s.service.platform.clipboard_set, text)
    s.service.audit.write("clipboard.write", device=s.device_id)
    return {}


@method("pc.screenshot", "screen.capture")
async def pc_screenshot(s: Session, p: Params) -> Reply:
    width, height = p.integer("w", 16, 320), p.integer("h", 16, 320)
    platform = s.service.platform
    s.service.audit.write("screen.capture", device=s.device_id, throttle=s.device_id)
    w, h, data = await asyncio.to_thread(lambda: fit(platform.screenshot(), width, height))
    return _picture(s, "screen.capture", w, h, data)


@method("pc.background", None)
async def pc_background(s: Session, p: Params) -> Reply:
    """The picture the user chose for their devices. No permission of its own: choosing it is the consent."""
    width, height = p.integer("w", 16, 320), p.integer("h", 16, 320)
    path = s.service.config_dir / BACKGROUND
    try:
        data = await asyncio.to_thread(lambda: cover(path.read_bytes(), width, height))
    except FileNotFoundError as e:
        raise RpcError("not_found", "No background is chosen on the computer yet.") from e
    except (OSError, ValueError, SyntaxError) as e:
        raise RpcError("unavailable", "The background cannot be read. Choose it again on the computer.") from e
    return _picture(s, None, width, height, data)


def _picture(s: Session, cap: str | None, w: int, h: int, data: bytes) -> Reply:
    xfer = s.outbox.reserve_transfer()
    result = {"xfer": xfer, "w": w, "h": h, "size": len(data), "fmt": "rgb565le"}
    return Reply(result, lambda: s.outbox.transfer(cap, xfer, data))


@method("pc.macros", "macros.run")
async def pc_macros(s: Session, p: Params) -> dict[str, Any]:
    return {"macros": s.service.launcher.macros()}


@method("pc.macro_run", "macros.run")
async def pc_macro_run(s: Session, p: Params) -> dict[str, Any]:
    s.service.launcher.run_macro(s.device_id, p.ident("id"))
    return {}


# -- input ----------------------------------------------------------------------


@method("input.move", "input.control", inline=True)
async def input_move(s: Session, p: Params) -> dict[str, Any]:
    dx, dy = (max(-400, min(400, round(p.number(axis)))) for axis in ("dx", "dy"))
    if dx or dy:
        s.service.platform.move(dx, dy)
    return {}


@method("input.button", "input.control", inline=True)
async def input_button(s: Session, p: Params) -> dict[str, Any]:
    s.held.button(p.choice("button", BUTTONS), p.choice("action", ("click", "double", "down", "up")))
    return {}


@method("input.scroll", "input.control", inline=True)
async def input_scroll(s: Session, p: Params) -> dict[str, Any]:
    dy, dx = (max(-50.0, min(50.0, p.number(axis, 0.0))) for axis in ("dy", "dx"))
    s.service.platform.scroll(dy, dx)
    return {}


@method("input.text", "input.control", inline=True)
async def input_text(s: Session, p: Params) -> dict[str, Any]:
    text = p.text("text", 512, empty=True)
    if any(ord(ch) < 32 and ch not in "\n\r\t" or ord(ch) == 127 for ch in text):
        raise RpcError("bad_request", "text: contains control characters")
    if text:
        s.service.platform.type_text(text)
    return {}


@method("input.key", "input.control", inline=True)
async def input_key(s: Session, p: Params) -> dict[str, Any]:
    key = p.text("key", 16, empty=True)
    if key not in NAMED_KEYS and (len(key) != 1 or not key.isprintable()):
        raise RpcError("bad_request", "key: unknown key")
    s.service.platform.press_key("space" if key == " " else key, p.choices("mods", MODIFIERS))
    return {}


# -- media ----------------------------------------------------------------------


@method("media.get", "media.control")
async def media_get(s: Session, p: Params) -> dict[str, Any]:
    return payload(await s.service.platform.media_state())


@method("media.cmd", "media.control")
async def media_cmd(s: Session, p: Params) -> dict[str, Any]:
    await s.service.platform.media_command(p.choice("cmd", MEDIA_COMMANDS))
    return {}


@method("media.art", "media.control")
async def media_art(s: Session, p: Params) -> Reply:
    size = p.integer("size", 16, 160)
    state = await s.service.platform.media_state()
    data = await s.service.platform.media_art(state.art_id) if state.art_id else None
    if data is None:
        raise RpcError("not_found", "no artwork")
    try:
        w, h, pixels = await asyncio.to_thread(fit_encoded, data, size)
    except (OSError, ValueError, SyntaxError) as e:
        raise RpcError("not_found", "the artwork cannot be read") from e
    return _picture(s, "media.control", w, h, pixels)


@method("media.subscribe", "media.control")
async def media_subscribe(s: Session, p: Params) -> dict[str, Any]:
    on = p.boolean("on")
    if s.media_listener is not None:
        s.service.media.remove(s.media_listener)
        s.media_listener = None
        s.outbox.drop_latest("media.state")
    if on:
        await s.service.platform.media_state()  # reports `unsupported` to the caller
        s.media_listener = lambda state: s.outbox.latest("media.state", "media.control", state)
        s.service.media.add(s.media_listener)
    return {}


# -- monitor ----------------------------------------------------------------------


@method("monitor.get", "monitor.read")
async def monitor_get(s: Session, p: Params) -> dict[str, Any]:
    return await asyncio.to_thread(s.service.monitor.sample)


@method("monitor.subscribe", "monitor.read")
async def monitor_subscribe(s: Session, p: Params) -> Reply:
    interval = p.integer("interval_ms", 0, 10000)
    if 0 < interval < 500:
        raise RpcError("bad_request", "interval_ms: must be 0 or 500 to 10000")
    if s.monitor_task is not None:
        s.monitor_task.cancel()
        with contextlib.suppress(asyncio.CancelledError):
            await s.monitor_task
        s.monitor_task = None
        s.outbox.drop_latest("monitor.sample")

    async def feed() -> None:
        while s.has("monitor.read"):
            sample = await asyncio.to_thread(s.service.monitor.sample)
            s.outbox.latest("monitor.sample", "monitor.read", sample)
            await asyncio.sleep(interval / 1000)

    def begin() -> None:
        s.monitor_task = asyncio.create_task(feed())

    return Reply({}, begin if interval else None)


@method("monitor.processes", "monitor.read")
async def monitor_processes(s: Session, p: Params) -> dict[str, Any]:
    sort, limit = p.choice("sort", ("cpu", "ram"), "cpu"), p.integer("limit", 1, 30, 10)
    return {"processes": await asyncio.to_thread(s.service.monitor.processes, sort, limit)}


# -- agents ------------------------------------------------------------------------


@method("agent.list", "agent.use")
async def agent_list(s: Session, p: Params) -> dict[str, Any]:
    return {"agents": await s.service.runs.describe()}


@method("agent.projects", "agent.use")
async def agent_projects(s: Session, p: Params) -> dict[str, Any]:
    return {
        "projects": [
            {"id": f.id, "name": clip(f.name, 80), "path": clip(f.path, 260)}
            for f in s.service.config.current.projects[:40]
        ]
    }


@method("agent.sessions", "agent.use")
async def agent_sessions(s: Session, p: Params) -> dict[str, Any]:
    adapter = s.service.runs.adapter(p.ident("agent"))
    found = await adapter.sessions(s.service.runs.project_path(p.ident("project")))
    return {"sessions": [{"id": x.id, "title": x.title, "updated": x.updated} for x in found[:20]]}


@method("agent.history", "agent.use")
async def agent_history(s: Session, p: Params) -> dict[str, Any]:
    adapter = s.service.runs.adapter(p.ident("agent"))
    path = s.service.runs.project_path(p.ident("project"))
    return {"messages": clip_history(await adapter.history(path, p.ident("session")))}


@method("agent.start", "agent.use")
async def agent_start(s: Session, p: Params) -> dict[str, Any]:
    run = await s.service.runs.start(
        p.ident("agent"), p.ident("project"), p.text("text", MAX_PROMPT), p.ident("session", None), s.device_id
    )
    return {"run": run.id}


@method("agent.runs", "agent.use")
async def agent_runs(s: Session, p: Params) -> dict[str, Any]:
    return {"runs": s.service.runs.list()}


@method("agent.attach", "agent.use")
async def agent_attach(s: Session, p: Params) -> Reply:
    run = s.service.runs.get(p.ident("run"))
    start = p.integer("from", 0, 2**31, 1)
    result = {"run": run.id, "state": run.state, "last_n": run.log.last_n}
    cursor = Cursor(run.log, "agent.event", "agent.use", max(1, start), run.render)
    return Reply(result, lambda: s.outbox.attach(run.id, cursor))


@method("agent.cancel", "agent.use")
async def agent_cancel(s: Session, p: Params) -> dict[str, Any]:
    s.service.runs.cancel(p.ident("run"), "device")
    return {}


@method("agent.approve", "agent.approve")
async def agent_approve(s: Session, p: Params) -> dict[str, Any]:
    if not s.has("agent.use"):
        raise RpcError("denied", "this device is not allowed to use agent.use")
    run = s.service.runs.get(p.ident("run"))
    run.decide(p.ident("req"), p.choice("decision", ("allow", "deny")) == "allow", "device")
    return {}


@method("agent.usage", "agent.use")
async def agent_usage(s: Session, p: Params) -> dict[str, Any]:
    usage = await s.service.runs.adapter(p.ident("agent")).usage()
    return {"available": usage.available, "reason": usage.reason, "windows": usage.windows}


# -- assistant -----------------------------------------------------------------------


@method("assistant.models", "agent.use")
async def assistant_models(s: Session, p: Params) -> dict[str, Any]:
    return {"backends": await s.service.assistant.models()}


@method("assistant.ask", "agent.use")
async def assistant_ask(s: Session, p: Params) -> Reply:
    exchange = await s.service.assistant.ask(
        s.device_id, p.ident("chat"), p.text("text", MAX_PROMPT), p.ident("backend", None), p.ident("model", None)
    )
    cursor = Cursor(exchange.log, "assistant.event", "agent.use", 1, exchange.render, until_done=True)
    return Reply({"run": exchange.id}, lambda: s.outbox.attach(exchange.id, cursor))


@method("assistant.cancel", "agent.use")
async def assistant_cancel(s: Session, p: Params) -> dict[str, Any]:
    s.service.assistant.cancel(s.device_id, p.ident("run"))
    return {}


@method("assistant.reset", "agent.use")
async def assistant_reset(s: Session, p: Params) -> dict[str, Any]:
    s.service.assistant.reset(s.device_id, p.ident("chat"))
    return {}


# -- files ----------------------------------------------------------------------------


@method("files.roots", "files.read")
async def files_roots(s: Session, p: Params) -> dict[str, Any]:
    return {"roots": s.service.files.roots()}


@method("files.list", "files.read")
async def files_list(s: Session, p: Params) -> dict[str, Any]:
    root, path = p.ident("root"), p.text("path", 1024, empty=True, default="")
    return await asyncio.to_thread(s.service.files.list, root, path)


@method("files.read", "files.read")
async def files_read(s: Session, p: Params) -> dict[str, Any]:
    root, path = p.ident("root"), p.text("path", 1024)
    return await asyncio.to_thread(s.service.files.read, root, path, p.integer("offset", 0, 2**40, 0))

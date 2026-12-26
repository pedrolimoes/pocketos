"""The user's configuration: one readable JSON file, validated on load."""

from __future__ import annotations

import json
import logging
import re
import secrets
from dataclasses import asdict, dataclass, field
from pathlib import Path
from typing import Any

from .private_file import write_private

log = logging.getLogger(__name__)
FILE = "config.json"

ICONS = (
    "terminal", "monitor", "globe", "code", "box", "video", "gamepad-2", "folder", "music", "blocks",
    "square-mouse-pointer", "message-circle", "film", "layers", "plus", "zap", "app-window",
)  # fmt: skip
STEP_KINDS = ("launch", "key", "text", "delay", "media", "volume")
MEDIA_COMMANDS = ("play", "pause", "toggle", "next", "prev", "shuffle", "repeat")
MODIFIERS = ("ctrl", "alt", "shift", "meta")
MAX_STEPS = 50
_COLOR = re.compile(r"#[0-9a-fA-F]{6}")
_ID = re.compile(r"[A-Za-z0-9_.\-]{1,64}")


class ConfigError(Exception):
    pass


@dataclass
class App:
    id: str
    name: str
    command: list[str]
    icon: str = "app-window"
    color: str = "#5b6b82"
    cwd: str | None = None


@dataclass
class Folder:
    """An approved project directory or file root."""

    id: str
    name: str
    path: str


@dataclass
class Macro:
    id: str
    name: str
    steps: list[dict[str, Any]]
    icon: str = "zap"
    color: str = "#ff8a1e"


@dataclass
class Config:
    name: str = ""
    port: int = 47811
    lan_enabled: bool = False
    dry_run_power: bool = False
    agents: dict[str, bool] = field(default_factory=lambda: {"claude": True, "codex": True})
    projects: list[Folder] = field(default_factory=list)
    file_roots: list[Folder] = field(default_factory=list)
    apps: list[App] = field(default_factory=list)
    macros: list[Macro] = field(default_factory=list)


def new_id(name: str, taken: set[str]) -> str:
    base = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")[:32] or "item"
    candidate = base
    while candidate in taken:
        candidate = f"{base}-{secrets.token_hex(2)}"
    return candidate


def _need(ok: bool, message: str) -> None:
    if not ok:
        raise ConfigError(message)


def _check_look(kind: str, item: App | Macro) -> None:
    _need(bool(_ID.fullmatch(item.id)), f"{kind} id {item.id!r} is not valid")
    _need(isinstance(item.name, str) and bool(item.name.strip()), f"{kind} {item.id} has no name")
    _need(item.icon in ICONS, f"{kind} {item.id}: icon must be one of {', '.join(ICONS)}")
    _need(bool(_COLOR.fullmatch(item.color)), f"{kind} {item.id}: color must look like #ff8a1e")


def check_step(step: Any) -> None:
    _need(isinstance(step, dict), "a macro step must be an object")
    kinds = [k for k in STEP_KINDS if k in step]
    _need(len(kinds) == 1, f"a macro step needs exactly one of {', '.join(STEP_KINDS)}")
    kind, value = kinds[0], step[kinds[0]]
    extra = set(step) - {kind} - ({"mods"} if kind == "key" else set())
    _need(not extra, f"unknown field in macro step: {', '.join(sorted(extra))}")
    whole = isinstance(value, int) and not isinstance(value, bool)
    if kind in ("launch", "key", "text"):
        _need(isinstance(value, str) and 0 < len(value) <= 2000, f"{kind} needs text")
    if kind == "key":
        mods = step.get("mods", [])
        _need(isinstance(mods, list) and all(m in MODIFIERS for m in mods), "mods: ctrl, alt, shift, meta")
    if kind == "delay":
        _need(whole and 0 <= value <= 10_000, "delay is 0 to 10000 milliseconds")
    if kind == "volume":
        _need(whole and 0 <= value <= 100, "volume is 0 to 100")
    if kind == "media":
        _need(value in MEDIA_COMMANDS, f"media is one of {', '.join(MEDIA_COMMANDS)}")


def check(config: Config) -> None:
    _need(isinstance(config.name, str), "name must be text")
    whole = isinstance(config.port, int) and not isinstance(config.port, bool)
    _need(whole and 0 <= config.port <= 65535, "port must be 0 to 65535")
    for flag in ("lan_enabled", "dry_run_power"):
        _need(isinstance(getattr(config, flag), bool), f"{flag} must be true or false")
    _need(all(isinstance(v, bool) for v in config.agents.values()), "agents: values must be true or false")
    for label, folders in (("project", config.projects), ("file root", config.file_roots)):
        for f in folders:
            _need(bool(_ID.fullmatch(f.id)), f"{label} id {f.id!r} is not valid")
            _need(Path(f.path).is_absolute(), f"{label} {f.id}: path must be absolute")
    for app in config.apps:
        _check_look("app", app)
        _need(
            isinstance(app.command, list) and bool(app.command) and all(isinstance(a, str) for a in app.command),
            f"app {app.id}: command must be a list of strings",
        )
    for macro in config.macros:
        _check_look("macro", macro)
        _need(isinstance(macro.steps, list) and len(macro.steps) <= MAX_STEPS, f"macro {macro.id}: too many steps")
        for step in macro.steps:
            check_step(step)
    for label, items in (
        ("project", config.projects), ("file root", config.file_roots), ("app", config.apps), ("macro", config.macros),
    ):  # fmt: skip
        ids = [i.id for i in items]
        _need(len(ids) == len(set(ids)), f"duplicate {label} id")


def parse(raw: dict[str, Any]) -> Config:
    try:
        known = {k: raw[k] for k in ("name", "port", "lan_enabled", "dry_run_power") if k in raw}
        config = Config(
            **known,
            agents={"claude": True, "codex": True} | dict(raw.get("agents", {})),
            projects=[Folder(**f) for f in raw.get("projects", [])],
            file_roots=[Folder(**f) for f in raw.get("file_roots", [])],
            apps=[App(**a) for a in raw.get("apps", [])],
            macros=[Macro(**m) for m in raw.get("macros", [])],
        )
    except (TypeError, ValueError) as e:
        raise ConfigError(str(e)) from e
    check(config)
    return config


class ConfigStore:
    """Holds the live configuration. Readers always go through `current`, so a
    change in the admin window applies to the next request."""

    def __init__(self, directory: Path) -> None:
        self.directory = directory
        self.path = directory / FILE
        self.fresh = not self.path.exists()
        self.current = Config()
        if not self.fresh:
            try:
                raw = json.loads(self.path.read_text("utf-8-sig"))
            except ValueError as e:
                raise ConfigError(f"{self.path}: {e}") from e
            if not isinstance(raw, dict):
                raise ConfigError(f"{self.path}: expected an object")
            self.current = parse(raw)

    def save(self) -> None:
        check(self.current)
        write_private(self.path, (json.dumps(asdict(self.current), indent=2, ensure_ascii=False) + "\n").encode())

    def add_folder(self, kind: str, path: str, name: str | None = None) -> Folder:
        """`kind` is `projects` or `file_roots`."""
        folders: list[Folder] = getattr(self.current, kind)
        real = Path(path).expanduser()
        if not real.is_dir():
            raise ConfigError(f"{path} is not a folder")
        real = real.resolve()
        for f in folders:
            if Path(f.path) == real:
                return f
        label = name or real.name or str(real)
        folder = Folder(new_id(label, {f.id for f in folders}), label, str(real))
        folders.append(folder)
        self.save()
        return folder

    def remove(self, kind: str, key: str) -> bool:
        items = getattr(self.current, kind)
        kept = [i for i in items if key not in (i.id, getattr(i, "path", None))]
        if len(kept) == len(items):
            return False
        setattr(self.current, kind, kept)
        self.save()
        return True

    def project(self, project_id: str) -> Folder | None:
        return next((p for p in self.current.projects if p.id == project_id), None)

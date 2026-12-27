"""Command line: runs the service and administers a running one."""

from __future__ import annotations

import argparse
import asyncio
import contextlib
import json
import logging
import logging.handlers
import sys
import time
from datetime import datetime
from pathlib import Path
from typing import Any

from . import __version__
from .admin_client import AdminClient, AdminFailure, NotRunning
from .capabilities import ALL
from .paths import resolve_config_dir


def _setup_logging(config_dir: Path, verbose: bool) -> None:
    folder = config_dir / "logs"
    folder.mkdir(parents=True, exist_ok=True)
    form = logging.Formatter("%(asctime)s %(levelname)s %(name)s: %(message)s")
    handlers: list[logging.Handler] = [
        logging.handlers.RotatingFileHandler(folder / "companion.log", maxBytes=500_000, backupCount=2, encoding="utf-8")
    ]
    if sys.stderr is not None:  # None under pythonw
        handlers.append(logging.StreamHandler())
    for h in handlers:
        h.setFormatter(form)
    logging.basicConfig(level=logging.INFO, handlers=handlers)
    logging.getLogger("pocketos_companion").setLevel(logging.DEBUG if verbose else logging.INFO)


async def _serve(config_dir: Path) -> None:
    from .admin import AdminServer
    from .service import Service

    service = Service(config_dir)
    await service.start()
    admin = AdminServer(service)
    try:
        await admin.start()
        where = "your local network" if service.config.current.lan_enabled else "this computer only"
        print(f"PocketOS companion {__version__} on port {service.port}, reachable from {where}", flush=True)
        await admin.stop_requested.wait()
    finally:
        await admin.stop()
        await service.stop()


def cmd_run(args: argparse.Namespace) -> int:
    from .config import ConfigError
    from .vault import VaultError

    with contextlib.suppress(NotRunning):
        AdminClient(args.dir).close()
        print("The companion is already running.", file=sys.stderr)
        return 1
    _setup_logging(args.dir, args.verbose)
    try:
        asyncio.run(_serve(args.dir))
    except KeyboardInterrupt:
        pass
    except (ConfigError, VaultError) as e:
        logging.getLogger(__name__).error("cannot start: %s", e)  # the window's service has no console
        print(f"Error: {e}", file=sys.stderr)
        return 1
    except OSError as e:
        logging.getLogger(__name__).error("cannot start listening: %s", e)
        print(f"Error: cannot start listening: {e}", file=sys.stderr)
        return 1
    return 0


def cmd_gui(args: argparse.Namespace) -> int:
    from .gui import main as gui_main

    return gui_main(args.dir, args.background)


def cmd_autostart(args: argparse.Namespace) -> int:
    from .launch import autostart as find

    autostart = find()
    if autostart is None:
        print("Start at sign-in is only available on Windows and macOS.", file=sys.stderr)
        return 1
    if args.state:
        try:
            autostart.turn(args.state == "on", args.dir)
        except OSError as e:
            print(f"Error: {e.strerror}", file=sys.stderr)
            return 1
    state = autostart.state(args.dir)
    print(f"Start at sign-in is {'turned off in Windows Settings, Apps, Startup' if state == 'blocked' else state}.")
    return 0


def cmd_quit(args: argparse.Namespace) -> int:
    """Used by the installer: returns when no file of the program is in use any more."""
    import psutil

    from .launch import instance as find

    waiting = []
    with contextlib.suppress(NotRunning, AdminFailure), AdminClient(args.dir) as admin:
        with contextlib.suppress(psutil.Error):
            waiting.append(psutil.Process(admin.call("status")["pid"]))
        admin.call("stop")
    instance = find()
    closed = instance is None or instance.close_window(args.dir)
    _, alive = psutil.wait_procs(waiting, timeout=15)
    if alive or not closed:
        print("The companion is still closing.", file=sys.stderr)
        return 1
    return 0


def _when(stamp: float | None) -> str:
    return datetime.fromtimestamp(stamp).strftime("%Y-%m-%d %H:%M") if stamp else "never"


def _spaced(code: str) -> str:
    return f"{code[:3]} {code[3:]}"


def cmd_status(admin: AdminClient, args: argparse.Namespace) -> int:
    s = admin.call("status")
    if args.json:
        s["pairing"]["pending"] = bool(s["pairing"]["pending"])  # the code is for `pair` only
        print(json.dumps(s, indent=2, ensure_ascii=False))
        return 0
    reach = f"{s['address']}:{s['port']} (LAN access on)" if s["lan"] else f"127.0.0.1:{s['port']} (this computer only)"
    print(f"{s['name']}: {reach}")
    print(f"Connected devices: {len(s['connected'])}")
    print(f"Pairing: {'open, %d s left' % s['pairing']['remaining'] if s['pairing']['open'] else 'closed'}")
    print(f"Active runs: {sum(r['state'] not in ('done', 'failed', 'cancelled') for r in s['runs'])}")
    print(f"Power actions: {'dry run' if s['dry_run_power'] else 'real'}")
    print(f"Master key: {s['key_storage']}\nConfiguration: {s['config_dir']}")
    return 0


def _await_pending(admin: AdminClient) -> dict[str, Any] | None:
    while True:
        pairing = admin.call("status")["pairing"]
        if pairing["pending"]:
            return pairing["pending"]
        if not pairing["open"]:
            return None
        time.sleep(0.3)


def _await_paired(admin: AdminClient) -> bool:
    """After approval, wait until the user has also confirmed on the device."""
    before = {(d["id"], d["paired_at"]) for d in admin.call("devices")}
    while True:
        status = admin.call("status")["pairing"]
        if not status["pending"]:
            time.sleep(0.2)
            now = {(d["id"], d["paired_at"]) for d in admin.call("devices")}
            return bool(now - before) or not status["open"]
        time.sleep(0.2)


def cmd_pair(admin: AdminClient, args: argparse.Namespace) -> int:
    if args.close:
        admin.call("pair.close")
        print("Pairing is closed.")
        return 0
    if args.open:
        print(f"Pairing is open for {admin.call('pair.open')['remaining']} seconds.")
        return 0
    if args.approve:
        # The caller names the code it read on the device, so the check that
        # defeats a machine in the middle still happens.
        if _await_pending(admin) is None:
            print("No device is waiting to be paired.", file=sys.stderr)
            return 1
        admin.call("pair.approve", code=args.approve)
        print("Approved. Confirm on the device to finish." if not _await_paired(admin) else "Paired.")
        return 0
    admin.call("pair.open")
    print("Pairing is open for 2 minutes. Start pairing on the device now.")
    try:
        pending = _await_pending(admin)
        if pending is None:
            print("No device asked to pair.", file=sys.stderr)
            return 1
        print(f"\n{pending['name']} ({pending['model'] or 'unknown model'}) from {pending['address']}")
        print(f"\n    {_spaced(pending['code'])}\n")
        answer = input("Does the device show exactly this code? [y/N] ")
    except (KeyboardInterrupt, EOFError):
        admin.call("pair.close")
        print("\nPairing was closed.", file=sys.stderr)
        return 1
    if answer.strip().lower() not in ("y", "yes"):
        admin.call("pair.reject")
        print("Rejected.")
        return 1
    admin.call("pair.approve", code=pending["code"])
    print("Approved. Tap \"Codes match\" on the device if you have not yet.")
    print("Paired." if _await_paired(admin) else "The device did not finish pairing.")
    return 0


def cmd_devices(admin: AdminClient, args: argparse.Namespace) -> int:
    devices = admin.call("devices")
    if not devices:
        print("No paired devices. Use `pair` to add one.")
    for d in devices:
        state = "connected" if d["connected"] else f"last seen {_when(d['last_seen'])}"
        print(f"{d['id'][:12]}  {d['name']} ({d['model']}), {state}\n              {', '.join(d['caps']) or 'nothing allowed'}")
    return 0


def cmd_revoke(admin: AdminClient, args: argparse.Namespace) -> int:
    admin.call("revoke", device=args.device)
    print("Revoked.")
    return 0


def cmd_caps(admin: AdminClient, args: argparse.Namespace) -> int:
    changes = {}
    for change in args.change:
        name = change[1:]
        if change[0] not in "+-" or name not in ALL:
            print(f"Write +name or -name with one of: {', '.join(ALL)}", file=sys.stderr)
            return 2
        changes[name] = change[0] == "+"
    allowed = admin.call("caps", device=args.device, changes=changes)
    for cap in ALL:
        print(f"  {'on ' if cap in allowed else 'off'}  {cap}")
    return 0


def cmd_background(admin: AdminClient, args: argparse.Namespace) -> int:
    if args.remove:
        admin.call("background.remove")
        print("Removed. A device keeps its copy until you remove it there.")
    elif args.picture:
        admin.call("background.set", path=str(Path(args.picture).expanduser().absolute()))
        print("Chosen. On the device, open Settings, Appearance, Picture to get it.")
    else:
        print("A picture is chosen." if admin.call("status")["background"] else "No picture is chosen.")
    return 0


def cmd_folders(admin: AdminClient, args: argparse.Namespace) -> int:
    kind = args.kind
    if args.action == "add":
        f = admin.call(f"{kind}.add", path=str(Path(args.path).expanduser().absolute()), name=args.name)
        print(f"Added {f['id']}: {f['path']}")
    elif args.action == "remove":
        admin.call(f"{kind}.remove", id=args.id)
        print("Removed.")
    else:
        for f in admin.call(kind):
            print(f"{f['id']}  {f['path']}")
    return 0


def cmd_apps(admin: AdminClient, args: argparse.Namespace) -> int:
    if args.action == "add":
        app = admin.call("apps.add", name=args.name, command=[args.program, *args.args], icon=args.icon, color=args.color)
        print(f"Added {app['id']}.")
    elif args.action == "remove":
        admin.call("apps.remove", id=args.id)
        print("Removed.")
    elif args.action == "detect":
        found = admin.call("apps.detect")
        print(f"Added {', '.join(found)}." if found else "Nothing new found.")
    else:
        for a in admin.call("apps"):
            print(f"{a['id']}  {a['name']}: {' '.join(a['command'])}")
    return 0


def cmd_agents(admin: AdminClient, args: argparse.Namespace) -> int:
    if args.action in ("on", "off"):
        admin.call("agents.enable", agent=args.agent, on=args.action == "on")
    for a in admin.call("agents"):
        state = "available" if a["available"] else a["reason"]
        print(f"{a['id']}  {a['name']} {a['version'] or ''}: {state}{' (experimental)' if a['experimental'] else ''}")
    return 0


def cmd_lan(admin: AdminClient, args: argparse.Namespace) -> int:
    admin.call("lan", on=args.state == "on")
    print(f"LAN access is {args.state}.")
    return 0


def cmd_dry_run(admin: AdminClient, args: argparse.Namespace) -> int:
    admin.call("dry_run", on=args.state == "on")
    print(f"Power actions are {'only simulated' if args.state == 'on' else 'real'}.")
    return 0


def cmd_logs(admin: AdminClient, args: argparse.Namespace) -> int:
    for e in admin.call("logs", count=args.count):
        facts = " ".join(f"{k}={v}" for k, v in e.items() if k not in ("ts", "event"))
        print(f"{datetime.fromtimestamp(e['ts']):%m-%d %H:%M:%S}  {e['event']}  {facts}")
    return 0


def cmd_stop(admin: AdminClient, args: argparse.Namespace) -> int:
    admin.call("stop")
    print("Stopping.")
    return 0


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="pocketos-companion", description="PocketOS desktop companion")
    parser.add_argument("--config-dir", help="use another configuration folder")
    parser.add_argument("--version", action="version", version=__version__)
    sub = parser.add_subparsers(dest="command", required=True)

    run = sub.add_parser("run", help="run the service")
    run.add_argument("-v", "--verbose", action="store_true")
    run.set_defaults(local=cmd_run)
    gui = sub.add_parser("gui", help="open the window and its icon, and start the service")
    gui.add_argument("--background", action="store_true", help="only show the icon")
    gui.set_defaults(local=cmd_gui)
    auto = sub.add_parser("autostart", help="start when you sign in")
    auto.add_argument("state", nargs="?", choices=("on", "off"))
    auto.set_defaults(local=cmd_autostart)
    sub.add_parser("quit", help="stop the service and close the window").set_defaults(local=cmd_quit)

    status = sub.add_parser("status", help="show the state of the service")
    status.add_argument("--json", action="store_true")
    status.set_defaults(admin=cmd_status)
    sub.add_parser("stop", help="stop the service").set_defaults(admin=cmd_stop)

    pair = sub.add_parser("pair", help="pair a device")
    which = pair.add_mutually_exclusive_group()
    which.add_argument("--open", action="store_true", help="open pairing and return at once")
    which.add_argument("--approve", metavar="CODE", help="approve the waiting device if it shows this code")
    which.add_argument("--close", action="store_true", help="close pairing")
    pair.set_defaults(admin=cmd_pair)

    sub.add_parser("devices", help="list paired devices").set_defaults(admin=cmd_devices)
    revoke = sub.add_parser("revoke", help="remove a device")
    revoke.add_argument("device", help="the id, or its beginning")
    revoke.set_defaults(admin=cmd_revoke)
    caps = sub.add_parser("caps", help="show or change what a device may do: +input.control -agent.use",
                          prefix_chars="/")  # fmt: skip
    caps.add_argument("device")
    caps.add_argument("change", nargs="*")
    caps.set_defaults(admin=cmd_caps)

    for kind, help_text in (("projects", "folders in which agents may work"), ("roots", "folders a device may read")):
        folder = sub.add_parser(kind, help=help_text)
        folder.set_defaults(admin=cmd_folders, kind=kind, action="list")
        actions = folder.add_subparsers(dest="action")
        actions.add_parser("list")
        add = actions.add_parser("add")
        add.add_argument("path")
        add.add_argument("--name")
        actions.add_parser("remove").add_argument("id", help="id or path")

    apps = sub.add_parser("apps", help="apps a device may launch")
    apps.set_defaults(admin=cmd_apps, action="list")
    actions = apps.add_subparsers(dest="action")
    actions.add_parser("list")
    actions.add_parser("detect")
    add = actions.add_parser("add")
    add.add_argument("name")
    add.add_argument("program")
    add.add_argument("args", nargs="*")
    add.add_argument("--icon")
    add.add_argument("--color")
    actions.add_parser("remove").add_argument("id")

    agents = sub.add_parser("agents", help="show agents, or turn one on or off")
    agents.add_argument("action", nargs="?", choices=("list", "on", "off"), default="list")
    agents.add_argument("agent", nargs="?", choices=("claude", "codex"))
    agents.set_defaults(admin=cmd_agents)

    for name, func, help_text in (
        ("lan", cmd_lan, "allow connections from the local network"),
        ("dry-run", cmd_dry_run, "only simulate power actions"),
    ):
        switch = sub.add_parser(name, help=help_text)
        switch.add_argument("state", choices=("on", "off"))
        switch.set_defaults(admin=func)
    background = sub.add_parser("background", help="the picture for a device's home and lock screen")
    what = background.add_mutually_exclusive_group()
    what.add_argument("picture", nargs="?", help="a JPEG, PNG, WebP, BMP or GIF file")
    what.add_argument("--remove", action="store_true")
    background.set_defaults(admin=cmd_background)
    logs = sub.add_parser("logs", help="show the audit log")
    logs.add_argument("-n", "--count", type=int, default=50)
    logs.set_defaults(admin=cmd_logs)
    return parser


def main(argv: list[str] | None = None) -> int:
    for stream in (sys.stdout, sys.stderr):
        if stream is not None and hasattr(stream, "reconfigure"):
            stream.reconfigure(errors="replace")
    parser = _parser()
    args = parser.parse_args(argv)
    if args.command == "agents" and args.action != "list" and not args.agent:
        parser.error("name the agent: claude or codex")
    args.dir = resolve_config_dir(args.config_dir)
    if hasattr(args, "local"):
        return args.local(args)
    try:
        with AdminClient(args.dir) as admin:
            return args.admin(admin, args)
    except NotRunning as e:
        print(f"Error: {e}. Start it with `pocketos-companion run`.", file=sys.stderr)
    except AdminFailure as e:
        print(f"Error: {e}", file=sys.stderr)
    return 1

"""The companion's window and tray icon. Talks to the service like the command line does."""

from __future__ import annotations

import contextlib
import io
import json
import logging
import queue
import sys
import threading
import tkinter as tk
from collections.abc import Callable
from datetime import datetime
from pathlib import Path
from tkinter import filedialog, messagebox
from typing import Any

from . import launch
from .admin_client import AdminClient, AdminFailure, NotRunning
from .gui_kit import ACCENT, BG, CARD, DANGER, MUTED, OK, SIDE, TEXT, Kit, Scroller, Switch
from .images import BACKGROUND

log = logging.getLogger(__name__)
PAGES = ("Devices", "Projects", "Apps", "Agents", "Settings", "Log")
Done = Callable[[Any], None]


class Backend(threading.Thread):
    """Runs admin calls off the interface thread."""

    def __init__(self, config_dir: Path, post: Callable[[Callable[[], None]], None], failed: Done) -> None:
        super().__init__(daemon=True)
        self._dir, self._post, self._failed = config_dir, post, failed
        self._jobs: queue.Queue[tuple[str, dict[str, Any], Done | None]] = queue.Queue()
        self._client: AdminClient | None = None
        self.busy = False

    def call(self, name: str, done: Done | None = None, **params: Any) -> None:
        self._jobs.put((name, params, done))

    def run(self) -> None:
        while True:
            name, params, done = self._jobs.get()
            self.busy = True
            try:
                if self._client is None:
                    self._client = AdminClient(self._dir)
                result = self._client.call(name, **params)
            except NotRunning:
                self._client = None
                self._post(lambda: self._failed(None))
            except AdminFailure as e:
                text = str(e)
                self._post(lambda text=text: self._failed(text))
            else:
                if done is not None:
                    self._post(lambda done=done, result=result: done(result))
            self.busy = not self._jobs.empty()


class Window:
    def __init__(self, config_dir: Path) -> None:
        self._dir = config_dir
        self._posted: queue.SimpleQueue[Callable[[], None]] = queue.SimpleQueue()  # signal handlers use it too
        self.root = tk.Tk()
        self.root.withdraw()
        self.kit = Kit(self.root)
        self.root.title("PocketOS Companion")
        self.root.configure(bg=BG)
        px = self.kit.px
        self.root.geometry(f"{px(900)}x{px(620)}")
        self.root.minsize(px(720), px(460))
        self._status: dict[str, Any] | None = None
        self._running: bool | None = None
        self._shown = ""  # what is on the page now, to redraw only on change
        self.page = "Devices"
        self._tray: Any = None
        self._build()
        self.backend = Backend(config_dir, self._posted.put, self._failure)
        self.backend.start()
        self.root.protocol("WM_DELETE_WINDOW", self._close)
        self.root.bind_all("<MouseWheel>", lambda e: self._body.wheel(e.delta))
        self._drain()
        self._poll()

    # -- frame ----------------------------------------------------------------------

    def _build(self) -> None:
        px = self.kit.px
        side = tk.Frame(self.root, bg=SIDE, width=px(190))
        side.pack(side="left", fill="y")
        side.pack_propagate(False)
        brand = tk.Label(side, text="PocketOS", font=self.kit.brand, fg=TEXT, bg=SIDE, anchor="w")
        brand.pack(fill="x", padx=px(20), pady=(px(22), px(18)))
        self._tabs: dict[str, tk.Label] = {}
        for name in PAGES:
            tab = tk.Label(side, text=name, font=self.kit.body, bg=SIDE, anchor="w", padx=px(20), pady=px(8), cursor="hand2", takefocus=1)
            tab.pack(fill="x")
            for key in ("<Button-1>", "<Return>", "<space>"):
                tab.bind(key, lambda e, name=name: self.show(name))
            tab.bind("<FocusIn>", lambda e, tab=tab: tab.config(bg=CARD))
            tab.bind("<FocusOut>", lambda e: self._mark_tab())
            self._tabs[name] = tab
        self._state = tk.Label(side, font=self.kit.small, fg=MUTED, bg=SIDE, anchor="w", justify="left", wraplength=px(155))
        self._state.pack(side="bottom", fill="x", padx=px(20), pady=px(18))
        main = tk.Frame(self.root, bg=BG)
        main.pack(side="left", fill="both", expand=True)
        self._head = tk.Frame(main, bg=BG)
        self._head.pack(fill="x", padx=(px(28), px(28)), pady=(px(22), px(14)))
        self._problem = tk.Label(main, font=self.kit.body, fg=DANGER, bg=BG, anchor="w", justify="left", wraplength=px(620))
        self._body = Scroller(self.kit, main)
        self._body.pack(fill="both", expand=True, padx=(px(28), px(10)), pady=(0, px(10)))
        self._mark_tab()

    def _mark_tab(self) -> None:
        for name, tab in self._tabs.items():
            here = name == self.page
            tab.config(fg=ACCENT if here else TEXT, bg=CARD if here else SIDE, font=self.kit.strong if here else self.kit.body)

    def _drain(self) -> None:
        with contextlib.suppress(queue.Empty):
            while True:
                self._posted.get_nowait()()
        self.root.after(40, self._drain)

    def _poll(self) -> None:
        if not self.backend.busy:
            self.backend.call("status", self._got_status)
        self.root.after(1000, self._poll)

    def _failure(self, problem: str | None) -> None:
        if problem is None:
            if self._running is not False:
                self._running, self._status, self._shown = False, None, ""
                self._state.config(text="Service not running", fg=DANGER)
                self._draw_stopped()
            return
        self._problem.config(text=problem)
        self._problem.pack(fill="x", padx=self.kit.px(28), pady=(0, self.kit.px(10)), before=self._body)
        self._refresh(force=True)

    def _got_status(self, status: dict[str, Any]) -> None:
        first = not self._running
        self._running, self._status = True, status
        reach = "Local network" if status["lan"] else "This computer only"
        count = len(status["connected"])
        self._state.config(text=f"Running\n{reach}\n{count} connected", fg=MUTED)
        self._refresh(force=first)

    def show(self, page: str) -> None:
        self.page, self._shown = page, ""
        self._problem.pack_forget()
        self._mark_tab()
        if self._running:
            self._clear(page)
            self._hint("Loading")
            self._refresh(force=True)

    def _clear(self, title: str) -> None:
        self._body.clear()
        for child in self._head.winfo_children():
            child.destroy()
        self.kit.label(self._head, title, font=self.kit.title).pack(side="left")

    def _act(self, name: str, **params: Any) -> None:
        self._problem.pack_forget()
        self.backend.call(name, lambda _: self._refresh(force=True), **params)

    def _refresh(self, force: bool = False) -> None:
        """Fetch what the page shows. The page is rebuilt only if that changed."""
        if force:
            self._shown = ""
        page = self.page
        draw = getattr(self, f"_draw_{page.lower()}")
        if page == "Devices":
            self.backend.call("devices", lambda d: self._show(page, draw, (d, self._pairing(), bool((self._status or {}).get("lan")))))
        elif page == "Projects":
            self.backend.call("projects", lambda a: self.backend.call("roots", lambda b: self._show(page, draw, (a, b))))
        elif page == "Apps":
            self.backend.call("apps", lambda a: self._show(page, draw, a))
        elif page == "Agents":
            s = self._status or {}
            live = ([r for r in s.get("runs", [])[:8]], s.get("approvals", []))
            self.backend.call("agents", lambda a: self._show(page, draw, (a, *live)))
        elif page == "Settings":
            s = self._status or {}
            keys = ("name", "port", "address", "lan", "dry_run_power", "key_storage", "config_dir", "background")
            self._show(page, draw, {k: s.get(k) for k in keys} | {"autostart": self._autostart(), "permissions": _permissions()})
        else:
            self.backend.call("logs", lambda e: self._show(page, draw, e), count=200)

    def _show(self, page: str, draw: Done, data: Any) -> None:
        shown = json.dumps(data, sort_keys=True)
        if page != self.page or shown == self._shown or not self._running:
            return
        self._shown = shown
        self._clear(page)
        draw(data)

    def _action(self, text: str, command: Callable[[], object], *, primary: bool = False) -> None:
        b = self.kit.button(self._head, text, command, kind="primary" if primary else "plain")
        b.pack(side="right", padx=(self.kit.px(8), 0))

    def _hint(self, text: str) -> None:
        self.kit.label(self._body.inner, text, fg=MUTED, wrap=600).pack(anchor="w", pady=(0, self.kit.px(12)))

    # -- pages -------------------------------------------------------------------------

    def _draw_stopped(self) -> None:
        self._clear("The service is not running")
        self._hint("Your device can only reach this computer while the companion service runs.")
        self.kit.button(self._body.inner, "Start service", self._start_service, kind="primary").pack(anchor="w")

    def _start_service(self) -> None:
        launch.start_service(self._dir)

    def _pairing(self) -> dict[str, Any]:
        """Pairing state without the countdown, which is updated in place."""
        p = (self._status or {}).get("pairing", {})
        if hasattr(self, "_countdown") and self._countdown.winfo_exists():
            self._countdown.config(text=f"{p.get('remaining', 0)} s left")
        return {"open": p.get("open"), "pending": p.get("pending")}

    def _draw_devices(self, data: Any) -> None:
        devices, pairing, lan = data
        kit, px = self.kit, self.kit.px
        pending = pairing["pending"]
        if pending or pairing["open"]:
            card = kit.card(self._body.inner)
            if pending:
                kit.label(card, f"{pending['name']} wants to pair", font=kit.strong).pack(anchor="w")
                kit.label(card, "Does the device show exactly this code?", fg=MUTED).pack(anchor="w")
                code = pending["code"]
                kit.label(card, f"{code[:3]} {code[3:]}", font=kit.code, fg=ACCENT).pack(anchor="w", pady=px(6))
                row = tk.Frame(card, bg=CARD)
                row.pack(anchor="w", pady=(px(4), 0))
                kit.button(row, "Codes match", lambda: self._act("pair.approve", code=code), kind="primary").pack(side="left")
                kit.button(row, "Reject", lambda: self._act("pair.reject"), kind="danger").pack(side="left", padx=px(8))
                if pending["device_confirmed"]:
                    kit.label(row, "Confirmed on the device", fg=OK).pack(side="left", padx=px(8))
            else:
                kit.label(card, "Waiting for a device", font=kit.strong).pack(anchor="w")
                kit.label(card, "On the device, open Settings and choose this computer.", fg=MUTED).pack(anchor="w")
                row = tk.Frame(card, bg=CARD)
                row.pack(anchor="w", pady=(px(10), 0))
                kit.button(row, "Stop", lambda: self._act("pair.close")).pack(side="left")
                remaining = (self._status or {}).get("pairing", {}).get("remaining", 0)
                self._countdown = kit.label(row, f"{remaining} s left", fg=MUTED)
                self._countdown.pack(side="left", padx=px(12))
        else:
            self._action("Pair a device", lambda: self._act("pair.open"), primary=True)
        if not lan:
            card = kit.card(self._body.inner)
            kit.button(card, "Turn on", lambda: self._act("lan", on=True)).pack(side="right")
            kit.label(card, "Local network access is off", font=kit.strong).pack(anchor="w")
            kit.label(card, "A PocketOS device on your Wi-Fi cannot reach this computer until you turn it on.", fg=MUTED, wrap=440).pack(anchor="w")
        if not devices and not pairing["open"]:
            self._hint("No device is paired yet.")
        for d in devices:
            self._device_card(d)

    def _device_card(self, d: dict[str, Any]) -> None:
        from .capabilities import DESCRIPTIONS

        kit, px = self.kit, self.kit.px
        card = kit.card(self._body.inner)
        top = tk.Frame(card, bg=CARD)
        top.pack(fill="x")
        kit.label(top, d["name"], font=kit.strong).pack(side="left")
        seen = "Connected" if d["connected"] else "Last seen " + _when(d["last_seen"])
        kit.label(top, seen, fg=OK if d["connected"] else MUTED).pack(side="left", padx=px(12))
        kit.button(top, "Remove", lambda: self._revoke(d), kind="danger").pack(side="right")
        grid = tk.Frame(card, bg=CARD)
        grid.pack(fill="x", pady=(px(12), 0))
        grid.columnconfigure((0, 1), weight=1, uniform="caps")
        for i, (cap, text) in enumerate(DESCRIPTIONS.items()):
            cell = tk.Frame(grid, bg=CARD)
            cell.grid(row=i // 2, column=i % 2, sticky="w", pady=px(3))

            def change(on: bool, cap: str = cap) -> None:
                self._act("caps", device=d["id"], changes={cap: on})

            Switch(kit, cell, cap in d["caps"], change).pack(side="left")
            kit.label(cell, text).pack(side="left", padx=px(8))

    def _revoke(self, d: dict[str, Any]) -> None:
        if messagebox.askyesno("Remove device", f"Remove {d['name']}? It has to be paired again to reconnect.", parent=self.root):
            self._act("revoke", device=d["id"])

    def _row(self, title: str, detail: str, remove: Callable[[], object] | None) -> None:
        kit = self.kit
        card = kit.card(self._body.inner)
        if remove:
            kit.button(card, "Remove", remove, kind="danger").pack(side="right")
        kit.label(card, title, font=kit.strong).pack(anchor="w")
        kit.label(card, detail, font=kit.small, fg=MUTED, wrap=480).pack(anchor="w")

    def _draw_projects(self, data: Any) -> None:
        kit, px = self.kit, self.kit.px
        for kind, title, hint, folders in (
            ("projects", "Agent projects", "Agents only start in these folders.", data[0]),
            ("roots", "Readable folders", "A device that may read files sees these folders and nothing else.", data[1]),
        ):
            head = tk.Frame(self._body.inner, bg=BG)
            head.pack(fill="x", pady=(0, px(8)))
            kit.label(head, title, font=kit.strong).pack(side="left")
            kit.button(head, "Add folder", lambda kind=kind: self._add_folder(kind)).pack(side="right")
            self._hint(hint)
            for f in folders:
                self._row(f["name"], f["path"], lambda kind=kind, f=f: self._act(f"{kind}.remove", id=f["id"]))
            tk.Frame(self._body.inner, bg=BG, height=px(14)).pack()

    def _add_folder(self, kind: str) -> None:
        path = filedialog.askdirectory(parent=self.root, mustexist=True)
        if path:
            self._act(f"{kind}.add", path=path)

    def _draw_apps(self, apps: Any) -> None:
        self._action("Add app", self._add_app)
        self._action("Find installed apps", lambda: self._act("apps.detect"))
        self._hint("A paired device can open these apps. It never sees or sends the command.")
        for a in apps:
            self._row(a["name"], " ".join(a["command"]), lambda a=a: self._act("apps.remove", id=a["id"]))

    def _add_app(self) -> None:
        path = filedialog.askopenfilename(parent=self.root, title="Choose a program")
        if path:
            command = ["open", "-a", path] if sys.platform == "darwin" else [str(Path(path))]
            self._act("apps.add", name=Path(path).stem, command=command)

    def _draw_agents(self, data: Any) -> None:
        agents, runs, approvals = data
        kit, px = self.kit, self.kit.px
        for a in approvals:
            card = kit.card(self._body.inner)
            kit.label(card, a["title"], font=kit.strong, fg=ACCENT).pack(anchor="w")
            kit.label(card, a["detail"], font=kit.mono, wrap=580).pack(anchor="w", pady=px(6))
            row = tk.Frame(card, bg=CARD)
            row.pack(anchor="w")
            ids = {"run": a["run"], "req": a["req"]}
            kit.button(row, "Allow", lambda ids=ids: self._act("run.approve", allow=True, **ids), kind="primary").pack(side="left")
            kit.button(row, "Deny", lambda ids=ids: self._act("run.approve", allow=False, **ids)).pack(side="left", padx=px(8))
        for a in agents:
            card = kit.card(self._body.inner)

            def enable(on: bool, agent: str = a["id"]) -> None:
                self._act("agents.enable", agent=agent, on=on)

            Switch(kit, card, a["enabled"], enable).pack(side="right")
            suffix = " (experimental)" if a["experimental"] else ""
            kit.label(card, f"{a['name']} {a['version'] or ''}{suffix}", font=kit.strong).pack(anchor="w")
            state = "Ready" if a["available"] else a["reason"]
            kit.label(card, state, fg=OK if a["available"] else MUTED, wrap=500).pack(anchor="w")
        if runs:
            kit.label(self._body.inner, "Recent runs", font=kit.strong).pack(anchor="w", pady=(px(10), px(8)))
        for r in runs:
            active = r["state"] not in ("done", "failed", "cancelled")
            card = kit.card(self._body.inner)
            if active:
                kit.button(card, "Cancel", lambda r=r: self._act("run.cancel", run=r["run"]), kind="danger").pack(side="right")
            kit.label(card, r["title"], wrap=480).pack(anchor="w")
            kit.label(card, f"{r['agent']}, {r['project']}, {r['state']}", font=kit.small, fg=MUTED).pack(anchor="w")

    def _draw_settings(self, s: Any) -> None:
        kit, px = self.kit, self.kit.px
        card = kit.card(self._body.inner)
        kit.label(card, "Name of this computer", font=kit.strong).pack(anchor="w")
        row = tk.Frame(card, bg=CARD)
        row.pack(fill="x", pady=(px(6), 0))
        name = kit.entry(row, s["name"] or "")
        name.pack(side="left", fill="x", expand=True, ipady=px(5))
        kit.button(row, "Save", lambda: self._act("name", name=name.get())).pack(side="left", padx=(px(8), 0))
        self._background_card(s["background"])
        for title, text, key, command in (
            ("Local network access", "Devices on your Wi-Fi can connect. When off, only programs on this computer can.", "lan", "lan"),
            ("Simulate power actions", "Sleep, restart and shut down requests are confirmed but not carried out.", "dry_run_power", "dry_run"),
        ):
            card = kit.card(self._body.inner)
            Switch(kit, card, bool(s[key]), lambda on, command=command: self._act(command, on=on)).pack(side="right")
            kit.label(card, title, font=kit.strong).pack(anchor="w")
            kit.label(card, text, fg=MUTED, wrap=480).pack(anchor="w")
        if s["autostart"]:
            card = kit.card(self._body.inner)
            Switch(kit, card, s["autostart"] != "off", self._turn_autostart).pack(side="right")
            kit.label(card, "Start when I sign in", font=kit.strong).pack(anchor="w")
            text = "The companion starts hidden, with its icon next to the clock."
            if sys.platform == "darwin":
                text = "The companion starts hidden, with its icon in the menu bar. macOS lists it under General, Login Items."
            if s["autostart"] == "blocked":
                text = "Turned off in Windows. Allow it in Windows Settings, Apps, Startup."
            kit.label(card, text, fg=MUTED, wrap=480).pack(anchor="w")
        self._permission_cards(s["permissions"])
        where = f"{s['address']}:{s['port']}" if s["lan"] else f"127.0.0.1:{s['port']}"
        key = "the system's keyring" if s["key_storage"] == "keyring" else "a private file, because no keyring is in use"
        card = kit.card(self._body.inner)
        for label, value in (("Address", where), ("Secrets are protected by", key), ("Configuration", s["config_dir"])):
            kit.label(card, label, font=kit.small, fg=MUTED).pack(anchor="w")
            kit.label(card, value or "", wrap=580).pack(anchor="w", pady=(0, px(8)))

    def _permission_cards(self, allowed: dict[str, bool]) -> None:
        """macOS only: what the user has to allow in System Settings."""
        kit, px = self.kit, self.kit.px
        for key, title, text in (
            ("control", "Accessibility", "Needed for a device's touchpad and keyboard."),
            ("screen", "Screen Recording", "Needed for a device's screen preview."),
        ):
            if key not in allowed:
                continue
            card = kit.card(self._body.inner)
            if allowed[key]:
                kit.label(card, "Allowed", fg=OK).pack(side="right")
            else:
                kit.button(card, "Allow", lambda key=key: self._ask_permission(key)).pack(side="right", padx=(px(12), 0))
                text += " Turn on PocketOS Companion in the list that opens, then quit and open it again."
            kit.label(card, title, font=kit.strong).pack(anchor="w")
            kit.label(card, text, fg=MUTED, wrap=480).pack(anchor="w")

    def _ask_permission(self, key: str) -> None:
        from pocketos_companion_macos import permissions

        permissions.ask(key)

    def _background_card(self, chosen: int | None) -> None:
        kit, px = self.kit, self.kit.px
        card = kit.card(self._body.inner)
        if chosen is not None and (image := _thumbnail(self._dir / BACKGROUND, px(96), px(64))):
            picture = tk.Label(card, image=image, bg=CARD, bd=0)
            picture.image = image  # type: ignore[attr-defined]  # Tk does not keep it
            picture.pack(side="right", padx=(px(12), 0))
        kit.label(card, "Device background", font=kit.strong).pack(anchor="w")
        text = "A picture for your device's home and lock screen. On the device, open Settings, Appearance, Picture to get it."
        kit.label(card, text, fg=MUTED, wrap=460).pack(anchor="w")
        row = tk.Frame(card, bg=CARD)
        row.pack(anchor="w", pady=(px(8), 0))
        kit.button(row, "Choose picture", self._choose_background).pack(side="left")
        if chosen is not None:
            kit.button(row, "Remove", lambda: self._act("background.remove")).pack(side="left", padx=(px(8), 0))

    def _choose_background(self) -> None:
        kinds = [("Pictures", "*.jpg *.jpeg *.png *.webp *.bmp *.gif")]
        path = filedialog.askopenfilename(parent=self.root, title="Choose a picture", filetypes=kinds)
        if path:
            self._act("background.set", path=path)

    def _autostart(self) -> str | None:
        autostart = launch.autostart()
        return autostart.state(self._dir) if autostart else None

    def _turn_autostart(self, on: bool) -> None:
        autostart = launch.autostart()
        try:
            if autostart:
                autostart.turn(on, self._dir)
        except OSError as e:
            self._failure(f"This could not be changed: {e.strerror}")
        self._refresh(force=True)

    def _draw_log(self, entries: Any) -> None:
        self._hint("What devices and agents did. Prompts, typed text and clipboard contents are never recorded.")
        text = tk.Text(
            self._body.inner, font=self.kit.mono, bg=CARD, fg=TEXT, relief="flat", wrap="word", bd=0,
            padx=self.kit.px(14), pady=self.kit.px(12), height=max(1, len(entries)), highlightthickness=0,
        )  # fmt: skip
        text.tag_config("time", foreground=MUTED)
        text.tag_config("event", foreground=ACCENT)
        for e in reversed(entries):
            facts = "  ".join(f"{k}={v}" for k, v in e.items() if k not in ("ts", "event"))
            text.insert("end", f"{datetime.fromtimestamp(e['ts']):%d %b %H:%M:%S}  ", "time")
            text.insert("end", e["event"], "event")
            text.insert("end", f"  {facts}\n")
        text.config(state="disabled")
        text.pack(fill="both", expand=True)

    # -- tray and life cycle -----------------------------------------------------------------

    def start_tray(self) -> None:
        mac = sys.platform == "darwin"
        try:
            import pystray

            item = pystray.MenuItem
            menu = pystray.Menu(
                item("Open", lambda: self._posted.put(self.reveal), default=True),
                item("Pair a device", lambda: self._posted.put(self._pair_from_tray)),
                pystray.Menu.SEPARATOR,
                item("Stop service and quit", lambda: self._posted.put(self._stop_and_quit)),
                item("Quit, keep the service running", lambda: self._posted.put(self.quit)),
            )
            self._tray = pystray.Icon("pocketos", _icon(), "PocketOS Companion", menu)
            # The icon joins the window's own main loop on macOS, where only the main
            # thread may draw it; by default pystray shows it from another one.
            self._tray.run_detached((lambda icon: None) if mac else None)
            if mac:
                self._tray.visible = True
        except Exception:
            log.exception("no tray icon")
            self._tray = None

    def reveal(self) -> None:
        self.root.deiconify()
        self._dark_title_bar()
        self.root.lift()
        if sys.platform == "darwin":
            import AppKit

            AppKit.NSApplication.sharedApplication().activateIgnoringOtherApps_(True)

    def join_mac(self) -> None:
        """What a Mac user expects of the Dock icon and the keyboard."""
        self.root.createcommand("::tk::mac::ReopenApplication", self.reveal)
        self.root.createcommand("::tk::mac::Quit", self._stop_and_quit)
        self.root.bind_all("<Command-w>", lambda e: self._close())

    def _dark_title_bar(self) -> None:
        if sys.platform == "win32":
            import ctypes

            self.root.update_idletasks()
            handle = ctypes.windll.user32.GetAncestor(self.root.winfo_id(), 2)
            use_dark = ctypes.c_int(1)
            ctypes.windll.dwmapi.DwmSetWindowAttribute(handle, 20, ctypes.byref(use_dark), 4)
        elif sys.platform == "darwin":
            with contextlib.suppress(tk.TclError):  # not in every version of Tk
                self.root.tk.call("::tk::unsupported::MacWindowStyle", "appearance", self.root, "darkaqua")

    def _pair_from_tray(self) -> None:
        self.reveal()
        self.show("Devices")
        self._act("pair.open")

    def _close(self) -> None:
        self.root.withdraw() if self._tray is not None else self.quit()

    def _stop_and_quit(self) -> None:
        self.backend.call("stop")
        self.root.after(500, self.quit)

    def quit(self) -> None:
        if self._tray is not None and sys.platform != "darwin":  # there it would stop the window's loop
            self._tray.stop()
        self.root.destroy()


def _when(stamp: float | None) -> str:
    return f"{datetime.fromtimestamp(stamp):%d %b, %H:%M}" if stamp else "never"


def _thumbnail(path: Path, width: int, height: int) -> tk.PhotoImage | None:
    from PIL import Image, ImageOps

    out = io.BytesIO()
    try:
        with Image.open(path) as image:
            ImageOps.fit(image, (width, height)).save(out, "PNG")
    except (OSError, ValueError, SyntaxError):
        return None
    return tk.PhotoImage(data=out.getvalue())


def _permissions() -> dict[str, bool]:
    if sys.platform != "darwin":
        return {}
    from pocketos_companion_macos import permissions

    return permissions.state()


def _icon(scale: int = 1) -> Any:
    """64 pixels wide and high, times `scale`."""
    from PIL import Image, ImageDraw

    image = Image.new("RGBA", (64 * scale, 64 * scale), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    for box, radius, color in (((14, 4, 50, 60), 8, ACCENT), ((19, 11, 45, 47), 3, SIDE), ((27, 51, 37, 55), 2, SIDE)):
        draw.rounded_rectangle(tuple(n * scale for n in box), radius * scale, fill=color)
    return image


def main(config_dir: Path, background: bool = False) -> int:
    instance = None
    if single := launch.instance():
        instance = single.Instance(config_dir, show=not background)
        if not instance.first:
            return 0
    if sys.platform == "win32":
        import ctypes

        with contextlib.suppress(OSError):
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
    window = Window(config_dir)
    if sys.platform == "win32":
        from PIL import ImageTk

        window.icon = ImageTk.PhotoImage(_icon())  # type: ignore[attr-defined]  # keep a reference
        window.root.iconphoto(True, window.icon)  # type: ignore[attr-defined]
    if sys.platform == "darwin":
        window.join_mac()
    window.start_tray()
    if instance is not None:
        instance.listen(lambda: window._posted.put(window.reveal), lambda: window._posted.put(window.quit))
    try:
        AdminClient(config_dir).close()
    except NotRunning:
        launch.start_service(config_dir)
    if not background or window._tray is None:
        window.reveal()
    window.root.mainloop()
    return 0

"""Colors and the few widgets that the window is made of."""

from __future__ import annotations

import sys
import tkinter as tk
from collections.abc import Callable
from tkinter import font as tkfont
from typing import Any

BG = "#14161a"
SIDE = "#101215"
CARD = "#1c1f25"
LINE = "#2a2e36"
TEXT = "#e9ebee"
MUTED = "#9aa1ac"
ACCENT = "#ff8a1e"
ON_ACCENT = "#1a0f03"
DANGER = "#ff6b5e"
OK = "#5fce8a"


class TextButton(tk.Label):
    """A button for macOS, where the native ones ignore their colors."""

    def __init__(self, parent: tk.Misc, command: Callable[[], object], **look: Any) -> None:
        for native in ("activebackground", "activeforeground"):
            look.pop(native)
        super().__init__(parent, takefocus=1, **look)
        self._command = command
        self.bind("<ButtonRelease-1>", self._released)
        self.bind("<space>", lambda e: self.invoke())

    def _released(self, event: tk.Event) -> None:
        if 0 <= event.x < self.winfo_width() and 0 <= event.y < self.winfo_height():
            self.invoke()

    def invoke(self) -> None:
        self._command()


class Kit:
    """Fonts and scaling, which depend on the screen."""

    def __init__(self, root: tk.Tk) -> None:
        self.scale = max(1.0, root.winfo_fpixels("1i") / 96)
        family = tkfont.nametofont("TkDefaultFont").actual("family")
        if sys.platform == "win32":
            family = "Segoe UI"
        point = 4 / 3 if sys.platform == "darwin" else 1  # a point is one pixel there, not 1/72 of 96
        self.body = (family, round(10 * point))
        self.small = (family, round(9 * point))
        self.strong = (family, round(10 * point), "bold")
        self.brand = (family, round(14 * point), "bold")
        self.title = (family, round(17 * point), "bold")
        self.code = (family, round(32 * point), "bold")
        self.mono = ("Consolas" if sys.platform == "win32" else "Menlo", round(9 * point))

    def px(self, n: float) -> int:
        return round(n * self.scale)

    def label(self, parent: tk.Misc, text: str, *, font: tuple | None = None, fg: str = TEXT, wrap: int = 0) -> tk.Label:
        return tk.Label(
            parent, text=text, font=font or self.body, fg=fg, bg=parent.cget("bg"), anchor="w", justify="left",
            wraplength=self.px(wrap) if wrap else 0,
        )  # fmt: skip

    def button(self, parent: tk.Misc, text: str, command: Callable[[], object], *, kind: str = "plain") -> tk.Button | TextButton:
        fill, ink = {"primary": (ACCENT, ON_ACCENT), "plain": (LINE, TEXT), "danger": (LINE, DANGER)}[kind]
        lit = {"primary": "#ffa04a", "plain": "#383d48", "danger": "#383d48"}[kind]
        make = TextButton if sys.platform == "darwin" else tk.Button
        b = make(
            parent, text=text, command=command, font=self.strong if kind == "primary" else self.body, bg=fill, fg=ink,
            activebackground=lit, activeforeground=ink, relief="flat", bd=0, padx=self.px(14), pady=self.px(5),
            cursor="hand2", highlightthickness=self.px(1), highlightbackground=fill, highlightcolor=TEXT,
        )  # fmt: skip
        b.bind("<Enter>", lambda e: b.config(bg=lit))
        b.bind("<Leave>", lambda e: b.config(bg=fill))
        b.bind("<Return>", lambda e: b.invoke())
        return b

    def card(self, parent: tk.Misc) -> tk.Frame:
        frame = tk.Frame(parent, bg=CARD, padx=self.px(18), pady=self.px(14))
        frame.pack(fill="x", pady=(0, self.px(10)))
        return frame

    def entry(self, parent: tk.Misc, value: str) -> tk.Entry:
        e = tk.Entry(
            parent, font=self.body, bg=BG, fg=TEXT, insertbackground=TEXT, relief="flat",
            highlightthickness=self.px(1), highlightbackground=LINE, highlightcolor=ACCENT,
        )  # fmt: skip
        e.insert(0, value)
        return e


class Switch(tk.Canvas):
    """An on/off switch that also works from the keyboard."""

    def __init__(self, kit: Kit, parent: tk.Misc, on: bool, command: Callable[[bool], object]) -> None:
        w, h = kit.px(36), kit.px(20)
        super().__init__(
            parent, width=w, height=h, bg=parent.cget("bg"), highlightthickness=kit.px(1),
            highlightbackground=parent.cget("bg"), highlightcolor=TEXT, cursor="hand2", takefocus=1,
        )  # fmt: skip
        self._size, self.on, self._command = (w, h, kit.px(3)), on, command
        self.bind("<Button-1>", self._toggle)
        self.bind("<space>", self._toggle)
        self.bind("<Return>", self._toggle)
        self._draw()

    def _toggle(self, _: object) -> None:
        self.on = not self.on
        self._draw()
        self._command(self.on)

    def _draw(self) -> None:
        w, h, gap = self._size
        inset = int(self.cget("highlightthickness"))
        fill = ACCENT if self.on else "#454b57"
        self.delete("all")
        for x in (0, w - h):
            self.create_oval(x + inset, inset, x + h + inset, h + inset, fill=fill, outline=fill)
        self.create_rectangle(h / 2 + inset, inset, w - h / 2 + inset, h + inset, fill=fill, outline=fill)
        x = w - h if self.on else 0
        self.create_oval(x + gap + inset, gap + inset, x + h - gap + inset, h - gap + inset, fill="#ffffff", outline="")


class Scroller(tk.Frame):
    """A vertically scrolling area; the bar only shows when there is more."""

    def __init__(self, kit: Kit, parent: tk.Misc) -> None:
        super().__init__(parent, bg=BG)
        self._canvas = tk.Canvas(self, bg=BG, highlightthickness=0)
        self._bar = tk.Canvas(self, bg=BG, width=kit.px(8), highlightthickness=0, cursor="arrow")
        self.inner = tk.Frame(self._canvas, bg=BG)
        window = self._canvas.create_window(0, 0, window=self.inner, anchor="nw")
        self._canvas.pack(side="left", fill="both", expand=True)
        self._bar.pack(side="right", fill="y", padx=(kit.px(6), kit.px(4)))
        self._canvas.config(yscrollcommand=self._draw_bar)
        self._canvas.bind("<Configure>", lambda e: self._canvas.itemconfig(window, width=e.width))
        self.inner.bind("<Configure>", lambda e: self._canvas.config(scrollregion=self._canvas.bbox("all")))
        self._bar.bind("<B1-Motion>", self._drag)
        self._bar.bind("<Button-1>", self._drag)

    def _draw_bar(self, first: str, last: str) -> None:
        a, b, h = float(first), float(last), self._bar.winfo_height()
        self._bar.delete("all")
        if b - a < 1:
            self._bar.create_rectangle(0, a * h, self._bar.winfo_width(), b * h, fill="#454b57", outline="")

    def _drag(self, event: tk.Event) -> None:
        a, b = self._canvas.yview()
        if b - a < 1:
            self._canvas.yview_moveto(event.y / max(1, self._bar.winfo_height()) - (b - a) / 2)

    def wheel(self, delta: int) -> None:
        a, b = self._canvas.yview()
        if b - a < 1:
            step = delta // 120 if abs(delta) >= 120 else delta
            self._canvas.yview_scroll(-step * 2, "units")

    def clear(self) -> None:
        for child in self.inner.winfo_children():
            child.destroy()

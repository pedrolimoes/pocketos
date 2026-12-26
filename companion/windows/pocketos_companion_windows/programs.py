"""Finding installed programs and starting approved ones."""

from __future__ import annotations

import glob
import os
import re
import shlex
import shutil
import subprocess
import winreg
from pathlib import Path

from pocketos_companion.config import App
from pocketos_companion.errors import RpcError


def _reg(root: int, key: str, value: str = "") -> str | None:
    try:
        with winreg.OpenKey(root, key) as k:
            data, _ = winreg.QueryValueEx(k, value)
            return data if isinstance(data, str) else None
    except OSError:
        return None


def _app_path(exe: str) -> str | None:
    key = rf"SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\{exe}"
    for root in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        path = _reg(root, key)
        if path and Path(path.strip('"')).is_file():
            return path.strip('"')
    return None


def _default_browser() -> tuple[str, str] | None:
    choice = r"Software\Microsoft\Windows\Shell\Associations\UrlAssociations\https\UserChoice"
    prog = _reg(winreg.HKEY_CURRENT_USER, choice, "ProgId")
    command = _reg(winreg.HKEY_CLASSES_ROOT, rf"{prog}\shell\open\command") if prog else None
    exe = None
    if command:
        exe = shlex.split(command, posix=False)[0].strip('"')
    if not exe or not Path(exe).is_file():
        exe = _app_path("chrome.exe") or _app_path("firefox.exe") or _app_path("msedge.exe")
    if not exe:
        return None
    known = {"chrome.exe": "Chrome", "msedge.exe": "Edge", "firefox.exe": "Firefox", "brave.exe": "Brave"}
    name = Path(exe).name.lower()
    return known.get(name, Path(exe).stem.title()), exe


def _steam_libraries() -> list[Path]:
    root = _reg(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath")
    if not root:
        return []
    libraries = [Path(root)]
    index = Path(root) / "steamapps/libraryfolders.vdf"
    if index.is_file():
        text = index.read_text("utf-8", "replace")
        libraries += [Path(m.replace("\\\\", "\\")) for m in re.findall(r'"path"\s+"([^"]+)"', text)]
    return [p / "steamapps/common" for p in libraries]


def _first(*patterns: str | Path | None) -> str | None:
    """First existing file. A `*` in the result stays, so that updates which move
    the program to a new version folder do not break the entry."""
    for p in patterns:
        if p and resolve(str(p)):
            return str(Path(p))
    return None


def resolve(program: str) -> str | None:
    if "*" in program:
        matches = [m for m in glob.glob(program) if Path(m).is_file()]
        return max(matches, key=os.path.getmtime) if matches else None
    if os.path.isabs(program):
        return program if Path(program).is_file() else None
    return shutil.which(program)


def detect() -> list[App]:
    local = Path(os.environ.get("LOCALAPPDATA", ""))
    files = Path(os.environ.get("PROGRAMFILES", r"C:\Program Files"))
    steam = _steam_libraries()
    apps: list[App] = []

    claude = shutil.which("claude")
    if claude:
        home = str(Path.home())
        terminal = shutil.which("wt")
        command = [terminal, "-d", home, claude] if terminal else ["cmd.exe", "/k", claude]
        apps.append(App("claude-terminal", "Claude Code", command, "terminal", "#ff8a1e", home))
    browser = _default_browser()
    if browser:
        apps.append(App("browser", browser[0], [browser[1]], "globe", "#3b82f6"))
    candidates = [
        ("vscode", "VS Code", "code", "#2f9bff", [
            local / "Programs/Microsoft VS Code/Code.exe", files / "Microsoft VS Code/Code.exe"]),
        ("cursor", "Cursor", "square-mouse-pointer", "#8b93a1", [
            local / "Programs/cursor/Cursor.exe", files / "Cursor/Cursor.exe"]),
        ("blender", "Blender", "box", "#f5792a", [
            files / "Blender Foundation/Blender */blender-launcher.exe",
            *(lib / "Blender/blender-launcher.exe" for lib in steam)]),
        ("obs", "OBS Studio", "video", "#7c5cff", [
            files / "obs-studio/bin/64bit/obs64.exe",
            *(lib / "OBS Studio/bin/64bit/obs64.exe" for lib in steam)]),
        ("steam", "Steam", "gamepad-2", "#66c0f4", [
            Path(_reg(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamExe") or "missing")]),
        ("roblox-studio", "Roblox Studio", "blocks", "#00a2ff", [
            local / "Roblox/Versions/*/RobloxStudioBeta.exe"]),
        ("explorer", "File Explorer", "folder", "#f6c343", [
            Path(os.environ.get("WINDIR", r"C:\Windows")) / "explorer.exe"]),
    ]  # fmt: skip
    for key, name, icon, color, paths in candidates:
        path = _first(*paths)
        if path:
            # OBS only starts from its own folder.
            apps.append(App(key, name, [path], icon, color, str(Path(path).parent) if key == "obs" else None))
    return apps


def launch(app: App) -> None:
    program = resolve(app.command[0])
    if program is None:
        raise RpcError("not_found", f"{app.name} is not installed where it used to be")
    try:
        subprocess.Popen(
            [program, *app.command[1:]],
            cwd=app.cwd or str(Path.home()),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            close_fds=True,
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP | subprocess.CREATE_BREAKAWAY_FROM_JOB,
        )
    except PermissionError:
        # Some job objects do not allow breaking away; start inside the job instead.
        subprocess.Popen([program, *app.command[1:]], cwd=app.cwd or str(Path.home()), close_fds=True)
    except OSError as e:
        raise RpcError("unavailable", f"{app.name} could not be started") from e

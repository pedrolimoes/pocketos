# PyInstaller recipe: one app with two programs. Run through scripts/build_mac_app.py.
import os
import sys
from pathlib import Path

from PyInstaller.utils.hooks import collect_submodules

here = Path(SPECPATH)
source = [str(here.parents[1] / "companion" / part) for part in ("common", "macos")]
sys.path[:0] = source  # an editable installation is invisible to PyInstaller
out = Path(os.environ["POCKETOS_PACKAGE_WORK"])
hidden = collect_submodules("pocketos_companion") + collect_submodules("pocketos_companion_macos")
hidden += ["pystray._darwin", "AppKit", "Quartz"]

# One analysis serves both programs, which only differ in their first script.
a = Analysis(
    [str(here.parent / "window.py"), str(here.parent / "console.py")],
    pathex=source,
    hiddenimports=hidden,
    datas=[(str(out / "licenses"), "licenses")],  # inside before the app is signed, or its signature breaks
    excludes=["pytest", "_pytest", "IPython", "numpy", "setuptools", "pocketos_companion.testclient"],
)
# The agent library carries a copy of Claude Code, which is not ours to pass on;
# the companion uses the user's own.
a.binaries = [b for b in a.binaries if "claude_agent_sdk" not in b[0]]
a.datas = [d for d in a.datas if "_bundled" not in d[0]]
pyz = PYZ(a.pure)


def program(script, other, name, console):
    return EXE(pyz, [s for s in a.scripts if s[0] != other], exclude_binaries=True, name=name, console=console, upx=False)


BUNDLE(
    COLLECT(
        program("window", "console", "PocketOS Companion", False),
        program("console", "window", "pocketos-companion", True),
        a.binaries, a.datas, upx=False, name="PocketOS Companion",
    ),
    name="PocketOS Companion.app",
    icon=str(out / "companion.icns"),
    bundle_identifier="io.pocketos.companion",  # also in pocketos_companion_macos/autostart.py
    version=os.environ["POCKETOS_PACKAGE_VERSION"],
    info_plist={
        "CFBundleExecutable": "PocketOS Companion",
        "CFBundleVersion": os.environ["POCKETOS_PACKAGE_VERSION"],
        "LSApplicationCategoryType": "public.app-category.utilities",
        "LSBackgroundOnly": False,  # PyInstaller would set it because of the command line program
        "LSMinimumSystemVersion": "12.0",
        "NSHighResolutionCapable": True,
        # macOS shows these when it asks. Without the first, it refuses without asking.
        "NSAppleEventsUsageDescription": "Lets a paired PocketOS device switch apps, control music, and restart or shut down this Mac.",
        "NSLocalNetworkUsageDescription": "Lets PocketOS devices on your network find and reach this Mac.",
        "NSDesktopFolderUsageDescription": "Used when you add a folder on the Desktop as a project or readable folder.",
        "NSDocumentsFolderUsageDescription": "Used when you add a folder in Documents as a project or readable folder.",
        "NSDownloadsFolderUsageDescription": "Used when you add a folder in Downloads as a project or readable folder.",
    },
)

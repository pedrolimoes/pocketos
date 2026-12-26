"""Builds the ESP32-S3 firmware: build_firmware.py [idf.py arguments, default: build].

Needs ESP-IDF v5.5.x. The location comes from IDF_PATH, or ~/esp/esp-idf.
This script never flashes unless "flash" is passed explicitly.
"""
import os, subprocess, sys
from pathlib import Path

if os.name == "nt":  # leaves the computer usable while it builds
    import ctypes
    ctypes.windll.kernel32.SetPriorityClass(ctypes.c_void_p(-1), 0x4000)
else:
    os.nice(15)

root = Path(__file__).resolve().parent.parent
idf = Path(os.environ.get("IDF_PATH") or Path.home() / "esp" / "esp-idf")
if not (idf / "tools" / "idf.py").exists():
    sys.exit(f"ESP-IDF not found at {idf}. Install v5.5.x or set IDF_PATH.")
env = {k: v for k, v in os.environ.items() if k not in ("MSYSTEM", "VIRTUAL_ENV", "PYTHONHOME", "PYTHONPATH")}
env["IDF_PATH"] = str(idf)
tools = Path(env.get("IDF_TOOLS_PATH") or Path.home() / ".espressif")
sub = ("Scripts", "python.exe") if os.name == "nt" else ("bin", "python")
py = next(iter(sorted((tools / "python_env").glob("idf5.5_*_env"), reverse=True)), None)
if not py:
    sys.exit("The ESP-IDF Python environment is missing. Run the ESP-IDF install script for esp32s3 first.")
py = py.joinpath(*sub)
out = subprocess.run([str(py), str(idf / "tools" / "idf_tools.py"), "export", "--format", "key-value"], env=env, capture_output=True, text=True, check=True).stdout
for line in out.splitlines():
    k, _, v = line.partition("=")
    if k and v:
        env[k] = v.replace("%PATH%", env.get("PATH", "")).replace("$PATH", env.get("PATH", ""))
build = Path(env.get("POCKETOS_FW_BUILD") or root / "build" / "firmware")
args = sys.argv[1:] or ["build"]
sys.exit(subprocess.run([str(py), str(idf / "tools" / "idf.py"), "-C", str(root / "firmware"), "-B", str(build),
                         "-D", f"SDKCONFIG={build / 'sdkconfig'}", *args], env=env).returncode)

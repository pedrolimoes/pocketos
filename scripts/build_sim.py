"""Configure and build the simulator. On Windows it finds MSVC by itself.

    python scripts/build_sim.py [--clean] [--target NAME]
Set POCKETOS_BUILD to use another build folder and
POCKETOS_DEPS to a folder with lvgl/ cjson/ mbedtls/ sdl2/ checkouts to build offline.
"""
import argparse, json, os, shutil, subprocess, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = Path(os.environ.get("POCKETOS_BUILD", ROOT / "build" / "sim"))


def msvc_env():
    vswhere = Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    out = subprocess.run([vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationPath"], capture_output=True, text=True, check=True).stdout.strip()
    if not out:
        sys.exit("No Visual Studio C++ tools found. Install the 'Desktop development with C++' workload.")
    bat = Path(out) / "VC/Auxiliary/Build/vcvars64.bat"
    env = subprocess.run(f'"{bat}" >nul && "{sys.executable}" -c "import os,json;print(json.dumps(dict(os.environ)))"',
                         shell=True, capture_output=True, text=True, check=True).stdout
    return json.loads(env.strip().splitlines()[-1])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clean", action="store_true")
    ap.add_argument("--target")
    a = ap.parse_args()
    if a.clean and BUILD.exists():
        shutil.rmtree(BUILD)
    env = dict(os.environ)
    if os.name == "nt" and not shutil.which("cl"):
        env = msvc_env()
    env["PATH"] = str(Path(sys.executable).parent) + os.pathsep + env.get("PATH", env.get("Path", ""))
    cmake = shutil.which("cmake", path=env["PATH"]) or sys.exit("cmake not found: pip install cmake ninja")
    if not (BUILD / "build.ninja").exists():
        cmd = [cmake, "-S", ROOT, "-B", BUILD, "-G", "Ninja"]
        if os.name == "nt":
            cmd += ["-DCMAKE_C_COMPILER=cl", "-DCMAKE_CXX_COMPILER=cl"]
        if deps := os.environ.get("POCKETOS_DEPS"):
            cmd += [f"-DFETCHCONTENT_SOURCE_DIR_{n.upper()}={Path(deps, n).as_posix()}" for n in ("lvgl", "cjson", "mbedtls", "sdl2")]
        subprocess.run(cmd, check=True, env=env)
    cmd = [cmake, "--build", BUILD] + (["--target", a.target] if a.target else [])
    sys.exit(subprocess.run(cmd, env=env).returncode)


main()

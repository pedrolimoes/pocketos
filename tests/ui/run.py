"""Run the UI scripts against the headless simulator.

    python tests/ui/run.py [name ...] [--shots DIR]

Every script starts with an empty state folder. "# restart" ends one simulator
process and starts the next on the same state, so persistence is really tested.
A script that begins with "# first start" sees the start screen and the first-time setup.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
SIM = Path(os.environ.get("POCKETOS_SIM", ROOT / "build/sim" / ("pocketos-sim.exe" if os.name == "nt" else "pocketos-sim")))


def run(script: Path, shots: Path | None) -> tuple[str, bool, str]:
    started, output = time.time(), ""
    with tempfile.TemporaryDirectory(prefix="pocketos-ui-") as tmp:
        Path(tmp, "shots").mkdir()
        parts = re.split(r"^# restart[ \t]*$", script.read_text(encoding="utf-8"), flags=re.MULTILINE)
        for n, part in enumerate(parts, 1):
            piece = Path(tmp, f"part{n}.txt")
            piece.write_text(part, encoding="utf-8")
            cmd = [SIM, "--headless", "--fast", "--state", Path(tmp, "state"), "--script", piece, "--shots", shots or Path(tmp, "shots")]
            if not parts[0].startswith("# first start"):
                cmd += ["--no-boot", "--no-setup"]
            try:
                p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=300)
            except subprocess.TimeoutExpired:
                return script.stem, False, f"part {n} did not finish within 300 s"
            if p.returncode:
                output = f"part {n}, exit code {p.returncode}\n" + "\n".join((p.stdout + p.stderr).splitlines()[-15:])
                return script.stem, False, output
    return script.stem, True, f"{len(parts)} part(s), {time.time() - started:.0f} s"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("names", nargs="*")
    ap.add_argument("--shots", type=Path)
    a = ap.parse_args()
    if a.shots:
        a.shots.mkdir(parents=True, exist_ok=True)
    scripts = [s for s in sorted(HERE.glob("*.txt")) if not a.names or s.stem in a.names]
    with ThreadPoolExecutor(3) as pool:
        results = list(pool.map(lambda s: run(s, a.shots), scripts))
    for name, ok, text in results:
        print(f"{'PASS' if ok else 'FAIL'}  {name}: {text}")
    return 0 if results and all(ok for _, ok, _ in results) else 1


sys.exit(main())

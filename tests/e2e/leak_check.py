"""Opens and closes every app repeatedly and reports how much memory stays allocated.

    python tests/e2e/leak_check.py [cycles]

Exit code 1 when memory still grows by more than 1 KB per opened app after warm-up.
"""
import subprocess
import sys
import tempfile
import time

import psutil
from sim import EXE

APPS = "setup agents pc monitor media assistant files settings apps devices sysinfo wifitools appcenter decks games clock notes calendar calculator".split()
cycles = int(sys.argv[1]) if len(sys.argv) > 1 else 60


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="pocketos-leak-") as tmp:
        p = subprocess.Popen([EXE, "--headless", "--fast", "--no-boot", "--no-setup", "--stdin", "--state", tmp], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        proc = psutil.Process(p.pid)

        def send(*commands: str) -> None:
            p.stdin.write("\n".join(commands) + "\n")
            p.stdin.flush()
            left = len(commands)
            while left:
                line = p.stdout.readline()
                if not line or line.startswith("SCRIPT FAIL"):
                    sys.exit(f"simulator: {line or 'ended'}")
                left -= line.strip() == "ok"

        send("drag 120 280 120 60 200", "wait 400")
        one = [c for a in APPS for c in (f"open {a}", "wait 60", f"close {a}", "wait 40")] + ["home", "wait 60"]
        used = []
        end = time.time() + 90
        for i in range(cycles):
            send(*one)
            used.append(proc.memory_info().vms if sys.platform != "win32" else proc.memory_info().private)
            if time.time() > end:
                break
        p.stdin.write("quit\n")
        p.stdin.flush()
        p.wait(20)
    n, warm = len(used), len(used) // 3
    if n < 9:
        print(f"only {n} cycles finished; no result")
        return 2
    per_open = (used[-1] - used[warm]) / (n - 1 - warm) / len(APPS)
    print(f"{n} cycles of {len(APPS)} apps. Private memory: {used[0] / 1e6:.2f} MB, after warm-up {used[warm] / 1e6:.2f} MB, end {used[-1] / 1e6:.2f} MB")
    print(f"growth after warm-up: {per_open:.0f} bytes per opened app")
    return 1 if per_open > 1024 else 0


sys.exit(main())

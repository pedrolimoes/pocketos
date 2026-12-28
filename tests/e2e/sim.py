"""Drives the real simulator binary over its stdin command interface."""
import os, queue, re, subprocess, threading, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = Path(os.environ.get("POCKETOS_SIM") or ROOT / "build" / "sim" / ("pocketos-sim.exe" if os.name == "nt" else "pocketos-sim"))


class ScriptError(AssertionError):
    pass


class Sim:
    def __init__(self, state, shots):
        Path(shots).mkdir(parents=True, exist_ok=True)
        self.p = subprocess.Popen([str(EXE), "--headless", "--no-boot", "--no-setup", "--stdin", "--state", str(state), "--shots", str(shots)],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace", bufsize=1)
        self.log, self.q = [], queue.Queue()
        threading.Thread(target=self._read, daemon=True).start()
        if "Swipe up to unlock" in self.texts():
            self.do("set lock_on_boot 0", "drag 120 280 120 60", "wait 500")

    def _read(self):
        for line in self.p.stdout:
            line = line.rstrip()
            self.log.append(line)
            self.q.put(line)
        self.q.put(None)

    def cmd(self, text, timeout=60):
        """One command; returns the lines it printed."""
        self.p.stdin.write(text + "\n")
        self.p.stdin.flush()
        out, end = [], time.time() + timeout
        while True:
            try:
                line = self.q.get(timeout=max(0.1, end - time.time()))
            except queue.Empty:
                raise ScriptError(f"no answer to '{text}'")
            if line is None:
                raise ScriptError(f"the simulator ended during '{text}': {self.log[-5:]}")
            if line == "ok":
                return out
            if line.startswith("SCRIPT FAIL"):
                raise ScriptError(f"{text}: {line} | screen: {self.texts() if 'dump' not in text else ''}")
            if not re.match(r"\[ *\d+\.\d+\]", line):  # device log lines stay in self.log
                out.append(line)

    def do(self, *commands):
        for c in commands:
            self.cmd(c)

    def texts(self):
        return [t[2:] for t in self.cmd("dump") if t.startswith("| ") and len(t) > 2]

    def close(self):
        try:
            self.p.stdin.write("quit\n")
            self.p.stdin.flush()
            self.p.wait(10)
        except Exception:
            self.p.kill()

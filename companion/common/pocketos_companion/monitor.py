"""System metrics. Everything is measured; what cannot be is null with a reason."""

from __future__ import annotations

import os
import sys
import threading
import time
from pathlib import Path
from typing import Any

import psutil

from .platform_api import Platform

_FRESH = 0.25
_STALE = 5.0
_LOOPBACK = ("loopback", "lo")


def _net_totals() -> tuple[int, int]:
    down = up = 0
    for name, c in psutil.net_io_counters(pernic=True).items():
        if not name.lower().startswith(_LOOPBACK):
            down += c.bytes_recv
            up += c.bytes_sent
    return down, up


class Monitor:
    """Shared by all devices; safe to call from several worker threads."""

    def __init__(self, platform: Platform) -> None:
        self._platform = platform
        self._lock = threading.Lock()
        self._process_lock = threading.Lock()
        self._sample: dict[str, Any] | None = None
        self._at = 0.0
        self._net = _net_totals()
        self._processes_at = 0.0
        psutil.cpu_percent()
        self._baseline_at = time.monotonic()
        drive = os.environ.get("SYSTEMDRIVE", "C:") if sys.platform == "win32" else "/"
        self._disk_name = drive
        self._disk_path = drive + "\\" if sys.platform == "win32" else drive

    def sample(self) -> dict[str, Any]:
        with self._lock:
            now = time.monotonic()
            if self._sample is not None and now - self._at < _FRESH:
                return self._sample
            if now - self._baseline_at > _STALE or now - self._baseline_at < 0.1:
                # Rates over a long gap would describe the past, not now.
                psutil.cpu_percent()
                self._net = _net_totals()
                self._baseline_at = time.monotonic()
                time.sleep(0.25)
            self._sample = self._measure()
            self._at = self._baseline_at
            return self._sample

    def _measure(self) -> dict[str, Any]:
        now = time.monotonic()
        elapsed = max(now - self._baseline_at, 0.001)
        cpu = psutil.cpu_percent()
        net = _net_totals()
        down, up = ((b - a) / elapsed for a, b in zip(self._net, net, strict=True))
        self._net, self._baseline_at = net, now
        memory = psutil.virtual_memory()
        disk = psutil.disk_usage(self._disk_path)
        gpu = self._platform.gpu()
        cpu_temp, no_temp = self._platform.cpu_temp()
        unsupported = dict(gpu.reasons)
        if cpu_temp is None:
            unsupported["cpu_temp"] = no_temp or "not available"
        battery = psutil.sensors_battery() if hasattr(psutil, "sensors_battery") else None
        if battery is None:
            unsupported["battery"] = unsupported["charging"] = "no battery"
        return {
            "ts": int(time.time()),
            "cpu": round(cpu, 1),
            "gpu": gpu.load,
            "ram": round(memory.percent, 1),
            "ram_used": memory.total - memory.available,
            "ram_total": memory.total,
            "cpu_temp": cpu_temp,
            "gpu_temp": gpu.temp,
            "disk_used": disk.used,
            "disk_total": disk.total,
            "disk_name": self._disk_name,
            # A counter that went backwards means an adapter disappeared.
            "net_down": max(0, round(down)),
            "net_up": max(0, round(up)),
            "uptime": int(time.time() - psutil.boot_time()),
            "battery": None if battery is None else round(battery.percent, 1),
            "charging": None if battery is None else bool(battery.power_plugged),
            "unsupported": unsupported,
        }

    def processes(self, sort: str, limit: int) -> list[dict[str, Any]]:
        with self._process_lock:
            if time.monotonic() - self._processes_at > _STALE:
                for p in psutil.process_iter(["cpu_percent"]):
                    pass
                time.sleep(0.4)
            cores = psutil.cpu_count() or 1
            rows = []
            for p in psutil.process_iter(["name", "cpu_percent", "memory_info"]):
                info = p.info
                if p.pid == 0 or not info["name"]:
                    continue  # pid 0 on Windows counts idle time as load
                memory = info["memory_info"]
                rows.append(
                    {
                        "name": Path(info["name"]).name[:48],
                        "cpu": round((info["cpu_percent"] or 0.0) / cores, 1),
                        "ram": memory.rss if memory else 0,
                    }
                )
            self._processes_at = time.monotonic()
        rows.sort(key=lambda r: r[sort], reverse=True)
        return rows[:limit]

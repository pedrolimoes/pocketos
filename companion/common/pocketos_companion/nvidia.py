"""NVIDIA GPU load and temperature through NVML."""

from __future__ import annotations

from .platform_api import Gpu


class Nvidia:
    def __init__(self) -> None:
        self._handle = None
        self._name: str | None = None
        self._reason = "no NVIDIA GPU"
        try:
            import pynvml

            self._nvml = pynvml
            pynvml.nvmlInit()
            self._handle = pynvml.nvmlDeviceGetHandleByIndex(0)
            name = pynvml.nvmlDeviceGetName(self._handle)
            self._name = name.decode() if isinstance(name, bytes) else name
        except Exception as e:  # NVMLError, or a missing library on machines without a driver
            self._reason = f"no NVIDIA GPU ({type(e).__name__})"

    def read(self) -> Gpu:
        if self._handle is None:
            return Gpu(reasons={"gpu": self._reason, "gpu_temp": self._reason})
        gpu = Gpu(name=self._name)
        try:
            gpu.load = float(self._nvml.nvmlDeviceGetUtilizationRates(self._handle).gpu)
        except self._nvml.NVMLError as e:
            gpu.reasons["gpu"] = str(e)
        try:
            gpu.temp = float(self._nvml.nvmlDeviceGetTemperature(self._handle, self._nvml.NVML_TEMPERATURE_GPU))
        except self._nvml.NVMLError as e:
            gpu.reasons["gpu_temp"] = str(e)
        return gpu

"""The licences of everything that the packaged companion contains."""

from __future__ import annotations

import sys
import sysconfig
from importlib import metadata
from pathlib import Path


def bundled(name: str) -> set[str]:
    """The distribution and everything it needs on this system."""
    from packaging.requirements import Requirement
    from packaging.utils import canonicalize_name

    found, todo = set(), [name]
    while todo:
        current = canonicalize_name(todo.pop())
        if current in found:
            continue
        try:
            needs = metadata.requires(current) or []
        except metadata.PackageNotFoundError:
            continue
        found.add(current)
        todo += [r.name for r in map(Requirement, needs) if r.marker is None or r.marker.evaluate({"extra": ""})]
    return found - {name}


def write_notices(folder: Path) -> list[str]:
    """Copies the licences of everything in the package. Returns the packages without one."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "PocketOS.txt").write_bytes((Path(__file__).resolve().parents[1] / "LICENSE.md").read_bytes())
    lines, missing = ["PocketOS Companion is under the license in PocketOS.txt. It contains these packages:\n"], []
    for name in sorted(bundled("pocketos-companion")):
        dist = metadata.distribution(name)
        info = dist.metadata
        classifiers = [c.rsplit(":: ", 1)[-1] for c in info.get_all("Classifier") or [] if c.startswith("License")]
        stated = info.get("License-Expression") or ", ".join(classifiers) or (info.get("License") or "").split("\n")[0]
        lines.append(f"{info['Name']} {dist.version}: {stated or 'not stated, see its files'}")
        texts = [
            f for f in dist.files or []
            if any(w in f.name.lower() for w in ("licen", "copying", "notice")) and f.suffix.lower() not in (".py", ".pyc")
        ]  # fmt: skip
        for i, f in enumerate(texts):
            target = folder / f"{info['Name']}{'' if i == 0 else f'-{i}'}.txt"
            target.write_bytes(Path(str(dist.locate_file(f))).read_bytes())
        if name == "nvidia-ml-py":  # its licence is only in the header of its module
            source = Path(str(dist.locate_file("pynvml.py"))).read_text("utf-8")
            (folder / f"{info['Name']}.txt").write_text(source.split("#####")[1], "utf-8")
        elif not texts:
            missing.append(f"{info['Name']} ({stated or 'not stated'})")
    lines.append(
        "\npystray is free software under the LGPL. Its source is at https://github.com/moses-palmer/pystray, and"
        "\nthe scripts/build_*_app.py of the PocketOS source build this program with a changed version of it."
    )
    lines.append(f"\nPython {sys.version.split()[0]}: PSF-2.0, with Tcl/Tk, OpenSSL and other libraries under their own licences")
    places = (Path(sys.base_prefix) / "LICENSE.txt", Path(sys.base_prefix) / "LICENSE", Path(sysconfig.get_path("stdlib")) / "LICENSE.txt")
    python = next((p for p in places if p.is_file()), None)
    if python:
        (folder / "Python.txt").write_bytes(python.read_bytes())
    else:
        missing.append("Python")
    (folder / "README.txt").write_text("\n".join(lines) + "\n", "utf-8")
    return missing

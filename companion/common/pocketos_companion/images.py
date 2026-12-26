"""Pictures for the device: RGB565, little endian."""

from __future__ import annotations

import io
import sys
from array import array
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from PIL.Image import Image


def to_rgb565(image: Image) -> bytes:
    red, green, blue = (band.tobytes() for band in image.convert("RGB").split())
    pixels = array(
        "H", [(r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3 for r, g, b in zip(red, green, blue, strict=True)]
    )
    if sys.byteorder == "big":
        pixels.byteswap()
    return pixels.tobytes()


def fit(image: Image, width: int, height: int) -> tuple[int, int, bytes]:
    """Scale down to fit the box, keeping the proportions."""
    from PIL import Image as Pil

    scale = min(width / image.width, height / image.height, 1.0)
    size = (max(1, round(image.width * scale)), max(1, round(image.height * scale)))
    small = image.convert("RGB").resize(size, Pil.Resampling.LANCZOS, reducing_gap=2.0)
    return small.width, small.height, to_rgb565(small)


def fit_encoded(data: bytes, size: int) -> tuple[int, int, bytes]:
    """The same for an encoded cover image, which comes from another program."""
    from PIL import Image as Pil

    with Pil.open(io.BytesIO(data)) as image:
        if image.width * image.height > 40_000_000:
            raise ValueError("image too large")
        image.draft("RGB", (size, size))
        return fit(image, size, size)

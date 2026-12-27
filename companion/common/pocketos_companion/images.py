"""Pictures for the device: RGB565, little endian."""

from __future__ import annotations

import io
import sys
from array import array
from pathlib import Path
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


# -- the device background ----------------------------------------------------

BACKGROUND = "background.jpg"
_FORMATS = ("JPEG", "PNG", "WEBP", "BMP", "GIF")


def import_background(source: Path) -> bytes:
    """The user's picture as a plain JPEG: upright, no larger than needed, and
    without the place, time and camera that a photo carries."""
    from PIL import Image as Pil
    from PIL import ImageOps

    try:
        with Pil.open(source, formats=_FORMATS) as image:
            if image.width * image.height > 120_000_000:
                raise ValueError("That picture is too large.")
            image.draft("RGB", (1600, 1600))
            upright = ImageOps.exif_transpose(image).convert("RGBA")
    except (OSError, SyntaxError, Pil.DecompressionBombError) as e:
        raise ValueError("That file cannot be used. Choose a JPEG, PNG, WebP, BMP or GIF picture.") from e
    upright.thumbnail((1600, 1600), Pil.Resampling.LANCZOS)
    flat = Pil.new("RGB", upright.size)
    flat.paste(upright, mask=upright.getchannel("A"))
    out = io.BytesIO()
    flat.save(out, "JPEG", quality=92)
    return out.getvalue()


def cover(data: bytes, width: int, height: int) -> bytes:
    """Fill the box completely and cut off what stands out, evenly on both sides."""
    from PIL import Image as Pil
    from PIL import ImageOps

    with Pil.open(io.BytesIO(data)) as image:
        return to_rgb565(ImageOps.fit(image.convert("RGB"), (width, height), Pil.Resampling.LANCZOS))

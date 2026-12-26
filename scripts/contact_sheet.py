"""Join simulator screenshots into one image: contact_sheet.py OUT.png [--scale N] [--cols N] SHOT.png..."""
import argparse
from pathlib import Path
from PIL import Image, ImageDraw

ap = argparse.ArgumentParser()
ap.add_argument("out"); ap.add_argument("shots", nargs="+")
ap.add_argument("--scale", type=int, default=2); ap.add_argument("--cols", type=int, default=4)
a = ap.parse_args()
ims = [(Path(p).stem, Image.open(p).convert("RGB")) for p in a.shots]
w = max(i.width for _, i in ims) * a.scale + 12
h = max(i.height for _, i in ims) * a.scale + 26
cols = min(a.cols, len(ims))
sheet = Image.new("RGB", (w * cols, h * -(-len(ims) // cols)), (70, 74, 84))
d = ImageDraw.Draw(sheet)
for n, (name, im) in enumerate(ims):
    x, y = n % cols * w + 6, n // cols * h + 18
    d.text((x, y - 14), name, fill="white")
    sheet.paste(im.resize((im.width * a.scale, im.height * a.scale), Image.NEAREST), (x, y))
sheet.save(a.out)

# -*- coding: utf-8 -*-
"""Turn the tour snapshots into a labelled film strip."""
import glob
import os
import re

from PIL import Image

ROOT = r"G:\sgl界面"
SRC = os.path.join(ROOT, "sgl-player", "build", "output")
OUT = os.path.join(ROOT, "sgl-player", "tour_strip.png")

files = sorted(glob.glob(os.path.join(SRC, "tour_*.bmp")))
print("frames:", len(files))
if not files:
    raise SystemExit

COLS = 6
CELL = 220
LABEL = 20
rows = (len(files) + COLS - 1) // COLS
sheet = Image.new("RGB", (COLS * (CELL + 8) + 8, rows * (CELL + LABEL + 8) + 8),
                  (20, 20, 20))
from PIL import ImageDraw
d = ImageDraw.Draw(sheet)
for i, f in enumerate(files):
    img = Image.open(f).convert("RGB").resize((CELL, CELL), Image.LANCZOS)
    col, row = i % COLS, i // COLS
    x = 8 + col * (CELL + 8)
    y = 8 + row * (CELL + LABEL + 8)
    sheet.paste(img, (x, y + LABEL))
    name = re.sub(r"^tour_\d+_", "", os.path.basename(f)).replace(".bmp", "")
    d.text((x, y + 4), "%02d %s" % (i + 1, name[:28]), fill=(210, 210, 210))
sheet.save(OUT)
print("wrote", OUT, sheet.size)

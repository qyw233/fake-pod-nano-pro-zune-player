# -*- coding: utf-8 -*-
"""Build a contact sheet: for every screen, reference on the left, SGL render on the right."""
import os

import numpy as np
from PIL import Image, ImageDraw

ROOT = r"G:\sgl界面"
REF = os.path.join(ROOT, "ref460")
SHOTS = os.path.join(ROOT, "shots")
OUT = os.path.join(ROOT, "sgl-player", "contact_sheet.png")

SCREENS = [
    ("menu", "raw_24.png"), ("nowplaying", "raw_25.png"), ("songs", "raw_26.png"),
    ("albums", "raw_27.png"), ("lyrics", "raw_28.png"), ("eq", "raw_29.png"),
    ("files", "raw_30.png"), ("settings", "raw_31.png"), ("controls", "raw_32.png"),
    ("volume", "raw_33.png"), ("lyricovl", "raw_34.png"),
]

CELL = 230
COLS = 4
ROWS = 6


def main():
    sheet = Image.new("RGB", (COLS * (CELL * 2 + 12) + 12, ROWS * (CELL + 30) + 12),
                      (16, 16, 16))
    d = ImageDraw.Draw(sheet)
    for i, (name, ref) in enumerate(SCREENS):
        col = i % COLS
        row = i // COLS
        x = 12 + col * (CELL * 2 + 12)
        y = 12 + row * (CELL + 30)
        r = Image.open(os.path.join(REF, ref)).convert("RGB").resize((CELL, CELL), Image.LANCZOS)
        s = Image.open(os.path.join(SHOTS, name + ".png")).convert("RGB").resize((CELL, CELL), Image.LANCZOS)
        sheet.paste(r, (x, y + 18))
        sheet.paste(s, (x + CELL + 4, y + 18))
        d.text((x, y + 4), "%s   ref | sgl" % name, fill=(200, 200, 200))
    sheet.save(OUT)
    print("wrote", OUT, sheet.size)


if __name__ == "__main__":
    main()

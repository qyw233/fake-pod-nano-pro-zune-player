# -*- coding: utf-8 -*-
"""Run the SDL player once per screen, save PNG shots and diff them against the design."""
import os
import subprocess
import sys

import numpy as np
from PIL import Image

ROOT = r"G:\sgl界面"
EXE = os.path.join(ROOT, "sgl-player", "build", "output", "sgl_player.exe")
WORK = os.path.join(ROOT, "sgl-player", "build", "output")
SHOTS = os.path.join(ROOT, "shots")
REF = os.path.join(ROOT, "ref460")

SCREENS = [
    ("menu", "raw_24.png"), ("nowplaying", "raw_25.png"), ("songs", "raw_26.png"),
    ("albums", "raw_27.png"), ("lyrics", "raw_28.png"), ("eq", "raw_29.png"),
    ("files", "raw_30.png"), ("settings", "raw_31.png"), ("controls", "raw_32.png"),
    ("volume", "raw_33.png"), ("lyricovl", "raw_34.png"),
]


def shoot(name):
    bmp = os.path.join(WORK, "%s.bmp" % name)
    if os.path.exists(bmp):
        os.remove(bmp)
    subprocess.run([EXE, "--screen=%s" % name, "--freeze", "--once",
                    "--shot=%s.bmp" % name, "--delay=500", "--assets=assets"],
                   cwd=WORK, timeout=60,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not os.path.exists(bmp):
        print("  !! no bmp for", name)
        return None
    img = Image.open(bmp).convert("RGB")
    os.makedirs(SHOTS, exist_ok=True)
    png = os.path.join(SHOTS, "%s.png" % name)
    img.save(png)
    return np.asarray(img).astype(np.int16)


def diff(name, shot):
    refp = os.path.join(REF, name if False else "")
    return shot


def main():
    only = sys.argv[1:] if len(sys.argv) > 1 else None
    rows = []
    for name, ref in SCREENS:
        if only and name not in only:
            continue
        shot = shoot(name)
        if shot is None:
            continue
        r = np.asarray(Image.open(os.path.join(REF, ref)).convert("RGB")).astype(np.int16)
        d = np.abs(shot - r)
        mean = d.mean()
        bad = (d.max(axis=2) > 30).sum()
        rows.append((name, mean, bad, 100.0 * bad / (460 * 460)))
        print("%-12s mean=%6.2f  bad=%6d  %5.2f%%" % (name, mean, bad,
                                                      100.0 * bad / (460 * 460)))
    print("-" * 46)
    if rows:
        print("overall mean %.2f  bad %.2f%%" %
              (sum(r[1] for r in rows) / len(rows),
               100.0 * sum(r[2] for r in rows) / (len(rows) * 460 * 460)))


if __name__ == "__main__":
    main()

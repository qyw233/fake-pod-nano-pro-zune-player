# -*- coding: utf-8 -*-
"""Measure ink bounding boxes of a colour/text region in both the reference and the render."""
import sys

import numpy as np
from PIL import Image

ROOT = r"G:\sgl界面"
PAIR = {
    "menu": "raw_24.png", "nowplaying": "raw_25.png", "songs": "raw_26.png",
    "albums": "raw_27.png", "lyrics": "raw_28.png", "eq": "raw_29.png",
    "files": "raw_30.png", "settings": "raw_31.png", "controls": "raw_32.png",
    "volume": "raw_33.png", "lyricovl": "raw_34.png",
}


def bbox(img, x0, y0, x1, y1, thr=60):
    sub = img[y0:y1, x0:x1].max(axis=2)
    ys, xs = np.where(sub > thr)
    if len(xs) == 0:
        return None
    return (xs.min() + x0, ys.min() + y0, xs.max() + x0, ys.max() + y0)


def main():
    name = sys.argv[1]
    ref = np.asarray(Image.open(r"%s\ref460\%s" % (ROOT, PAIR[name])).convert("RGB")).astype(int)
    shot = np.asarray(Image.open(r"%s\shots\%s.png" % (ROOT, name)).convert("RGB")).astype(int)
    boxes = []
    for spec in sys.argv[2:]:
        x0, y0, x1, y1 = (int(v) for v in spec.split(","))
        r = bbox(ref, x0, y0, x1, y1)
        s = bbox(shot, x0, y0, x1, y1)
        boxes.append((spec, r, s))
        if r and s:
            print("%-22s ref=%s shot=%s  dx=%+d dy=%+d dw=%+d dh=%+d" % (
                spec, r, s, s[0] - r[0], s[1] - r[1],
                (s[2] - s[0]) - (r[2] - r[0]), (s[3] - s[1]) - (r[3] - r[1])))
        else:
            print("%-22s ref=%s shot=%s" % (spec, r, s))


if __name__ == "__main__":
    main()

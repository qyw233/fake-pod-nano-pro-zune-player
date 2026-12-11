# -*- coding: utf-8 -*-
"""Compare one rendered screen with its reference: side-by-side, diff heat map, region stats."""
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
REGIONS = {
    "lyrics": [("header", 0, 20, 460, 100), ("l1", 0, 120, 460, 170),
               ("l2", 0, 165, 460, 220), ("l3", 0, 220, 460, 310),
               ("l4", 0, 305, 460, 355), ("l5", 0, 355, 460, 410),
               ("bar", 0, 440, 460, 460)],
    "eq": [("header", 0, 20, 460, 90), ("pills", 0, 90, 460, 145),
           ("vals", 0, 145, 460, 182), ("bands", 0, 182, 460, 405),
           ("freq", 0, 405, 460, 440)],
    "files": [("header", 0, 20, 460, 82), ("rows", 0, 82, 460, 375),
              ("bar", 0, 375, 460, 460)],
    "settings": [("header", 0, 20, 460, 90), ("shuffle", 0, 90, 460, 168),
                 ("sleep", 0, 168, 460, 246), ("bright", 0, 246, 460, 352),
                 ("accent", 0, 352, 460, 460)],
}


def main():
    name = sys.argv[1]
    ref = np.asarray(Image.open(r"%s\ref460\%s" % (ROOT, PAIR[name])).convert("RGB")).astype(np.int16)
    shot = np.asarray(Image.open(r"%s\shots\%s.png" % (ROOT, name)).convert("RGB")).astype(np.int16)
    d = np.abs(ref - shot)
    bad = (d.max(axis=2) > 30)

    print("%s: mean=%.2f bad=%d" % (name, d.mean(), bad.sum()))
    for label, x0, y0, x1, y1 in REGIONS.get(name, []):
        r = d[y0:y1, x0:x1]
        b = bad[y0:y1, x0:x1]
        print("  %-8s mean=%6.2f  bad=%5d (%.1f%%)" %
              (label, r.mean(), b.sum(), 100.0 * b.sum() / b.size))

    if len(sys.argv) > 2:
        # side by side with amplified diff in the middle
        amp = np.clip(d.max(axis=2) * 4, 0, 255).astype(np.uint8)
        heat = np.stack([amp, np.zeros_like(amp), np.zeros_like(amp)], axis=2)
        canvas = np.zeros((460, 460 * 3 + 20, 3), dtype=np.uint8)
        canvas[:, :460] = ref.astype(np.uint8)
        canvas[:, 470:930] = heat
        canvas[:, 940:1400] = shot.astype(np.uint8)
        Image.fromarray(canvas).save(sys.argv[2])
        print("wrote", sys.argv[2])


if __name__ == "__main__":
    main()

# -*- coding: utf-8 -*-
"""Compare an sgl_player BMP snapshot with one static reference page."""
import sys

import numpy as np
from PIL import Image, ImageDraw


def load_ours(path):
    im = Image.open(path).convert("RGB")
    if im.size != (460, 460):
        im = im.resize((460, 460))
    return im


def main():
    ours, ref, out = sys.argv[1], sys.argv[2], sys.argv[3]
    a = load_ours(ours)
    b = Image.open(ref).convert("RGB")
    aa = np.asarray(a).astype(np.int16)
    bb = np.asarray(b).astype(np.int16)
    d = np.abs(aa - bb).max(axis=2)
    changed = (d > 24).mean() * 100.0
    print("changed %.2f%%  mean abs %.2f  max %d" % (changed, np.abs(aa - bb).mean(), d.max()))

    heat = np.zeros((460, 460, 3), dtype=np.uint8)
    heat[:, :, 0] = np.clip(d * 3, 0, 255)
    heat[:, :, 1] = np.clip(d, 0, 255) // 3

    sheet = Image.new("RGB", (460 * 3 + 16, 460 + 18), (20, 20, 22))
    sheet.paste(b, (0, 18))
    sheet.paste(a, (460 + 8, 18))
    sheet.paste(Image.fromarray(heat), (920 + 16, 18))
    dr = ImageDraw.Draw(sheet)
    dr.text((4, 4), "reference", fill=(255, 200, 80))
    dr.text((464 + 8, 4), "ours", fill=(255, 200, 80))
    dr.text((920 + 20, 4), "diff x3 (%.2f%%)" % changed, fill=(255, 200, 80))
    sheet.save(out)
    print("wrote", out)


if __name__ == "__main__":
    main()

# -*- coding: utf-8 -*-
"""Generate every asset of the 460x460 player UI.

  demo/assets/fonts.c    4bpp SGL fonts (Segoe UI Light + Microsoft YaHei UI subset)
  demo/assets/assets.h   asset table for the port layer
  demo/assets/<name>.bin raw RGB565 pixmaps

Backgrounds come from tools/design_bg.py renders (text / state removed), cover
art is cropped from the reference renders so it matches Chrome pixel for pixel.
"""
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = r"G:\sgl界面"
REF = os.path.join(ROOT, "ref460")
OUT = os.path.join(ROOT, "sgl-player", "demo", "assets")
os.makedirs(OUT, exist_ok=True)

SEGOE_LIGHT = r"C:\Windows\Fonts\segoeuil.ttf"
SEGOE_BOLD = r"C:\Windows\Fonts\segoeuib.ttf"
YAHEI_LIGHT = (r"C:\Windows\Fonts\msyhl.ttc", 1)   # Microsoft YaHei UI Light

# ---- pixel art references ------------------------------------------------
CROPS = {
    # name        source png       x    y    w    h
    "status":   ("bg_t3.png",       0,   0, 460,  30),
    "alb0":     ("raw_27.png",     20, 104, 200, 200),
    "alb1":     ("raw_27.png",    240, 104, 200, 200),
    "alb2":     ("raw_27.png",     20, 380, 200,  80),
    "alb3":     ("raw_27.png",    240, 380, 200,  80),
    "thumb0":   ("raw_26.png",     20, 116,  64,  64),
    "thumb1":   ("raw_26.png",     20, 204,  64,  64),
    "thumb2":   ("raw_26.png",     20, 292,  64,  64),
    "thumb3":   ("raw_26.png",     20, 380,  64,  64),
}
FULL_BG = {
    "bg_menu": "bg_t1.png",
    "bg_np":   "bg_t2.png",
    "bg_ctrl": "bg_t2b.png",
    "bg_vol":  "bg_t2c.png",
    "bg_lyr":  "bg_t2d.png",
}

# ---- fonts ---------------------------------------------------------------
ASCII_SIZES = [14, 15, 16, 18, 20, 22, 24, 26, 28, 30, 32, 36, 44, 46, 50, 52]
CJK_SIZES = [16, 24, 28, 30, 32, 46, 50]
BOLD_SIZES = [20]
DIGIT_SIZE = 170

LYRICS = ["街灯把影子拉得很长", "雨落在霓虹的边缘", "把时间调慢一点点",
          "让这一刻停在耳边", "夜还很长，别说再见"]
TITLES = ["雾中岛屿", "林夕岚"]
CJK_CHARS = sorted({c for s in LYRICS + TITLES for c in s})
MIDDLE_DOT = 0xB7


def rgb565(arr):
    """uint8 HxWx3 -> uint16 RGB565"""
    a = arr.astype(np.int32)
    r5 = (a[:, :, 0] * 31 + 127) // 255
    g6 = (a[:, :, 1] * 63 + 127) // 255
    b5 = (a[:, :, 2] * 31 + 127) // 255
    return ((r5 << 11) | (g6 << 5) | b5).astype(np.uint16)


def write_bin(name, img):
    arr = np.asarray(img.convert("RGB"))
    val = rgb565(arr)
    path = os.path.join(OUT, name + ".bin")
    val.astype("<u2").tofile(path)
    return img.size


# ---------------------------------------------------------------- glyphs
def glyph_bitmap(font, ch, canvas=220, anchor=(110, 190)):
    img = Image.new("L", (canvas, canvas), 0)
    d = ImageDraw.Draw(img)
    d.text(anchor, ch, font=font, fill=255, anchor="ls")
    bbox = img.getbbox()
    adv = int(round(font.getlength(ch) * 16.0))
    if bbox is None:
        return adv, 0, 0, 0, 0, b""
    x0, y0, x1, y1 = bbox
    top_from_baseline = anchor[1] - y0
    return (adv, x1 - x0, y1 - y0, x0 - anchor[0],
            top_from_baseline - (y1 - y0), img.crop(bbox).tobytes())


def emit_font(f, name, ttf, size, codepoints, cjk_list, cjk_face):
    if cjk_face:
        lat = ImageFont.truetype(ttf, size)
        cjk = ImageFont.truetype(cjk_face[0], size, index=cjk_face[1])
    else:
        lat = cjk = ImageFont.truetype(ttf, size)

    ascent, descent = lat.getmetrics()
    blob = bytearray()
    table = []

    def add(font, ch):
        adv, bw, bh, ox, oy, data = glyph_bitmap(font, ch)
        table.append((len(blob), adv, bw, bh, ox, oy))
        if data:
            m = np.frombuffer(data, dtype=np.uint8)
            q = (m.astype(np.int32) * 15 + 127) // 255
            for i in range(0, q.size, 2):
                hi = int(q[i]) & 0x0F
                lo = int(q[i + 1]) & 0x0F if i + 1 < q.size else 0
                blob.append((hi << 4) | lo)
        while len(blob) % 4:
            blob.append(0)

    table.append((0, 0, 0, 0, 0, 0))          # reserved slot 0
    uni = []
    if codepoints[0] == 32:
        for cp in codepoints:                 # ASCII 32..126 -> slots 1..95
            add(lat, chr(cp))
        add(lat, chr(MIDDLE_DOT))             # slot 96
        uni = [(32, 95, 1), (MIDDLE_DOT, 1, 96)]
        tab = 97
        for ch in cjk_list:
            add(cjk, ch)
            uni.append((ord(ch), 1, tab))
            tab += 1
    else:                                     # digits-only face
        for cp in codepoints:
            add(lat, chr(cp))
        uni = [(codepoints[0], len(codepoints), 1)]

    f.write("/* ---- %s : %s %dpx ---- */\n" % (name, os.path.basename(ttf), size))
    f.write("static const uint8_t %s_bitmap[] = {\n" % name)
    for i in range(0, len(blob), 16):
        f.write("    " + ",".join("0x%02x" % b for b in blob[i:i + 16]) + ",\n")
    f.write("};\n\n")
    f.write("static const sgl_font_table_t %s_tab[] = {\n" % name)
    for off, adv, bw, bh, ox, oy in table:
        f.write("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d,"
                " .ofs_x = %d, .ofs_y = %d},\n" % (off, adv, bw, bh, ox, oy))
    f.write("};\n\n")
    f.write("static const sgl_font_unicode_t %s_unicode[] = {\n" % name)
    for off, ln, to in uni:
        f.write("    { .offset = %d, .len = %d, .list = NULL, .tab_offset = %d },\n"
                % (off, ln, to))
    f.write("};\n\n")
    f.write("const sgl_font_t %s = {\n" % name)
    f.write("    .bitmap = %s_bitmap,\n" % name)
    f.write("    .table = %s_tab,\n" % name)
    f.write("    .font_table_size = SGL_ARRAY_SIZE(%s_tab),\n" % name)
    f.write("    .font_height = %d,\n" % (ascent + descent))
    f.write("    .unicode = %s_unicode,\n" % name)
    f.write("    .unicode_num = SGL_ARRAY_SIZE(%s_unicode),\n" % name)
    f.write("    .base_line = %d,\n" % descent)
    f.write("    .bpp = 4,\n")
    f.write("    .format = SGL_FONT_FMT_NORMAL,\n")
    f.write("};\n\n")
    return len(blob), len(table)


def make_fonts():
    path = os.path.join(OUT, "fonts.c")
    total = 0
    with open(path, "w", encoding="utf-8") as f:
        f.write("/* auto-generated by tools/make_app_assets.py - do not edit */\n")
        f.write("#include <sgl_core.h>\n#include <sgl_font.h>\n\n")
        for size in ASCII_SIZES:
            cjk = CJK_CHARS if size in CJK_SIZES else []
            n, g = emit_font(f, "font%d" % size, SEGOE_LIGHT, size,
                             list(range(32, 127)), cjk, YAHEI_LIGHT)
            total += n
            print("  font%-3d glyphs=%-3d bytes=%d" % (size, g, n))
        for size in BOLD_SIZES:
            n, g = emit_font(f, "font%db" % size, SEGOE_BOLD, size,
                             list(range(32, 127)), [], None)
            total += n
            print("  font%db glyphs=%-3d bytes=%d" % (size, g, n))
        n, g = emit_font(f, "font%dd" % DIGIT_SIZE, SEGOE_LIGHT, DIGIT_SIZE,
                         list(range(48, 58)), [], None)
        total += n
        print("  font%dd glyphs=%-3d bytes=%d" % (DIGIT_SIZE, g, n))
    print("fonts.c total bitmap bytes:", total)


def make_images():
    entries = []
    for name, src in FULL_BG.items():
        img = Image.open(os.path.join(REF, src)).convert("RGB")
        w, h = write_bin(name, img)
        entries.append((name, w, h))
    for name, (src, x, y, w, h) in CROPS.items():
        img = Image.open(os.path.join(REF, src)).convert("RGB").crop((x, y, x + w, y + h))
        write_bin(name, img)
        entries.append((name, w, h))

    with open(os.path.join(OUT, "assets.h"), "w", encoding="utf-8") as f:
        f.write("/* auto-generated by tools/make_app_assets.py - do not edit */\n")
        f.write("#ifndef ASSETS_H\n#define ASSETS_H\n\n")
        f.write("#include <sgl_core.h>\n#include <sgl_font.h>\n\n")
        f.write("enum {\n")
        for i, (name, w, h) in enumerate(entries):
            f.write("    ASSET_%s = %d,   /* %dx%d */\n" % (name.upper(), i, w, h))
        f.write("    ASSET_COUNT\n};\n\n")
        f.write("typedef struct { const char *file; uint16_t w, h; } asset_info_t;\n")
        f.write("extern const asset_info_t asset_table[ASSET_COUNT];\n")
        f.write("sgl_pixmap_t *asset_pixmap(int id);   /* port layer fills these */\n")
        f.write("void assets_init(const char *dir);\n\n")
        for size in ASCII_SIZES:
            f.write("extern const sgl_font_t font%d;\n" % size)
        for size in CJK_SIZES:
            f.write("extern const sgl_font_t font%dc;   /* CJK subset companion */\n" % size)
        for size in BOLD_SIZES:
            f.write("extern const sgl_font_t font%db;\n" % size)
        f.write("extern const sgl_font_t font%dd;\n\n" % DIGIT_SIZE)
        f.write("#endif /* ASSETS_H */\n")

    with open(os.path.join(OUT, "asset_table.c"), "w", encoding="utf-8") as f:
        f.write("/* auto-generated by tools/make_app_assets.py - do not edit */\n")
        f.write('#include "assets.h"\n\n')
        f.write("const asset_info_t asset_table[ASSET_COUNT] = {\n")
        for name, w, h in entries:
            f.write('    [ASSET_%s] = { "%s.bin", %d, %d },\n' % (name.upper(), name, w, h))
        f.write("};\n")
    print("images:", len(entries))


if __name__ == "__main__":
    only = sys.argv[1] if len(sys.argv) > 1 else "all"
    if only in ("all", "img"):
        make_images()
    if only in ("all", "font"):
        make_fonts()

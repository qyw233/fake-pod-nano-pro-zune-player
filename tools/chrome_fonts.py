# -*- coding: utf-8 -*-
"""Rasterise the UI glyphs with Chrome itself so SGL text matches the design
pixel for pixel (same rasteriser, same gamma, same hinting).

For every font size a page of SVG <text> cells is rendered headlessly; each cell
puts one glyph's baseline at a known position.  The screenshot is sliced back
into 4bpp glyph bitmaps and advances are read from getComputedTextLength().
The existing PIL metrics (font_height / base_line) are kept, so baselines do not
move - only the glyph pixels and advance widths become the browser's.
"""
import json
import math
import os
import re
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageFont

ROOT = r"G:\sgl界面"
OUT = os.path.join(ROOT, "sgl-player", "demo", "assets")
CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROFILE = os.path.join(tempfile.gettempdir(), "sglfonts")

SEGOE_LIGHT = r"C:\Windows\Fonts\segoeuil.ttf"
SEGOE_BOLD = r"C:\Windows\Fonts\segoeuib.ttf"

ASCII_SIZES = [14, 15, 16, 17, 18, 20, 22, 24, 26, 28, 30, 32, 36, 44, 46, 48, 50, 52]
BOLD_SIZES = [20, 22]
DIGIT_SIZE = 170
MIDDLE_DOT = 0xB7

LATIN_FAMILY = "'Segoe UI'"


def esc(ch):
    return (ch.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;"))


def build_page(size, chars, family, weight):
    """Grid of one glyph per cell; returns (html, cells) with cell coordinates."""
    cell_w = int(math.ceil(size * 2.4))
    cell_h = int(math.ceil(size * 2.6))
    cols = 14
    rows = int(math.ceil(len(chars) / cols))
    width = cols * cell_w
    height = rows * cell_h
    pad_x = int(round(size * 0.5))
    baseline_off = int(round(cell_h * 0.78))

    parts = []
    cells = []
    for i, ch in enumerate(chars):
        cx = (i % cols) * cell_w
        cy = (i // cols) * cell_h
        parts.append(
            '<text id="g%d" x="%d" y="%d" font-size="%d" font-weight="%d" '
            'font-family="%s" fill="#ffffff" xml:space="preserve">%s</text>'
            % (i, cx + pad_x, cy + baseline_off, size, weight, family, esc(ch)))
        cells.append((cx, cy, cx + pad_x, cy + baseline_off))

    html = f"""<!DOCTYPE html><html><head><meta charset="utf-8">
<style>html,body{{margin:0;padding:0;background:#000}}svg{{display:block}}</style>
</head><body>
<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}">
{''.join(parts)}
</svg>
<script>
window.addEventListener('load', function () {{
  setTimeout(function () {{
    var adv = [];
    for (var i = 0; i < {len(chars)}; i++) {{
      var el = document.getElementById('g' + i);
      adv.push(el.getComputedTextLength());
    }}
    var pre = document.createElement('pre');
    pre.id = 'ADV';
    pre.textContent = JSON.stringify(adv);
    document.body.appendChild(pre);
  }}, 60);
}});
</script></body></html>"""
    return html, cells, width, height


def run_page(key, html, width, height):
    tmp = os.path.join(tempfile.gettempdir(), "font_%s.html" % key)
    open(tmp, "w", encoding="utf-8").write(html)
    url = "file:///" + tmp.replace("\\", "/")
    png = os.path.join(tempfile.gettempdir(), "font_%s.png" % key)
    if os.path.exists(png):
        os.remove(png)
    subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                    "--force-device-scale-factor=1",
                    "--user-data-dir=" + PROFILE + "_p",
                    "--screenshot=" + png,
                    "--window-size=%d,%d" % (width, height),
                    "--virtual-time-budget=4000", url],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    dump = os.path.join(tempfile.gettempdir(), "font_%s.dom" % key)
    with open(dump, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu",
                        "--user-data-dir=" + PROFILE + "_d",
                        "--dump-dom", "--virtual-time-budget=4000", url],
                       stdout=f, stderr=subprocess.DEVNULL, check=False)
    dom = open(dump, encoding="utf-8", errors="replace").read()
    m = re.search(r'<pre id="ADV">(.*?)</pre>', dom, re.S)
    adv = json.loads(m.group(1)) if m else [0.0] * 200
    return np.asarray(Image.open(png).convert("L")).astype(np.int32), adv


def glyph_from(img, cell, size):
    """Slice one glyph: returns (box_w, box_h, ofs_x, ofs_y, alpha bytes)."""
    cx, cy, gx, baseline = cell
    x0, y0 = cx, cy
    x1, y1 = min(cx + int(size * 2.4), img.shape[1]), min(cy + int(size * 2.6), img.shape[0])
    sub = img[y0:y1, x0:x1]
    ys, xs = np.where(sub > 4)
    if len(xs) == 0:
        return 0, 0, 0, 0, b""
    ix0, iy0, ix1, iy1 = xs.min(), ys.min(), xs.max(), ys.max()
    ofs_x = (x0 + ix0) - gx
    top_from_baseline = baseline - (y0 + iy0)
    box_w = ix1 - ix0 + 1
    box_h = iy1 - iy0 + 1
    return box_w, box_h, ofs_x, top_from_baseline - box_h, sub[iy0:iy1 + 1, ix0:ix1 + 1]


def pack4(mask):
    q = (mask.astype(np.int32) * 15 + 127) // 255
    flat = q.reshape(-1)
    out = bytearray()
    for i in range(0, flat.size, 2):
        hi = int(flat[i]) & 0x0F
        lo = int(flat[i + 1]) & 0x0F if i + 1 < flat.size else 0
        out.append((hi << 4) | lo)
    return out


STATS = []


def emit_font(f, name, size, chars, family, weight, ttf):
    key = name
    html, cells, w, h = build_page(size, chars, family, weight)
    img, adv = run_page(key, html, w, h)

    lat = ImageFont.truetype(ttf, size)
    ascent, descent = lat.getmetrics()

    blob = bytearray()
    table = [None]
    uni = []
    for i, ch in enumerate(chars):
        bw, bh, ox, oy, mask = glyph_from(img, cells[i], size)
        table.append((len(blob), int(round(adv[i] * 16.0)), bw, bh, ox, oy))
        if bw and bh:
            blob += pack4(mask)
        while len(blob) % 4:
            blob.append(0)

    if chars and chars[0] == ' ':
        uni = [(32, 95, 1), (MIDDLE_DOT, 1, 96)]
    else:
        uni = [(ord(chars[0]), len(chars), 1)]

    f.write("/* ---- %s : %dpx, rasterised by Chrome ---- */\n" % (name, size))
    f.write("static const uint8_t %s_bitmap[] = {\n" % name)
    for i in range(0, len(blob), 16):
        f.write("    " + ",".join("0x%02x" % b for b in blob[i:i + 16]) + ",\n")
    f.write("};\n\n")
    f.write("static const sgl_font_table_t %s_tab[] = {\n" % name)
    for t in table:
        if t is None:
            f.write("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0,"
                    " .ofs_x = 0, .ofs_y = 0},\n")
            continue
        off, aw, bw, bh, ox, oy = t
        f.write("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d,"
                " .ofs_x = %d, .ofs_y = %d},\n" % (off, aw, bw, bh, ox, oy))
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
    STATS.append((name, size, len(blob), len(table)))
    print("  %-9s size=%-3d bytes=%d glyphs=%d" % (name, size, len(blob), len(table)))


def main():
    out = os.path.join(OUT, "fonts.c")
    with open(out, "w", encoding="utf-8") as f:
        f.write("/* auto-generated by tools/chrome_fonts.py - do not edit */\n")
        f.write("#include <sgl_core.h>\n#include <sgl_font.h>\n\n")
        latin = [chr(c) for c in range(32, 127)] + [chr(MIDDLE_DOT)]
        for size in ASCII_SIZES:
            emit_font(f, "font%d" % size, size, latin, LATIN_FAMILY, 300, SEGOE_LIGHT)
        for size in BOLD_SIZES:
            emit_font(f, "font%db" % size, size, list(latin), LATIN_FAMILY, 700,
                      SEGOE_BOLD)
        emit_font(f, "font%dd" % DIGIT_SIZE, DIGIT_SIZE,
                  [chr(c) for c in range(48, 58)], LATIN_FAMILY, 300,
                  SEGOE_LIGHT)
    total = sum(s[2] for s in STATS)
    print("total bitmap bytes:", total)


if __name__ == "__main__":
    main()

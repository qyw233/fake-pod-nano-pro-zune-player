# -*- coding: utf-8 -*-
"""Build every bitmap the 460x460 player needs.

Sources
  ref460/img_src/dyn_0[0-2].jpg   the three cover images embedded in the design
  ref460/pages/...                (not used here)

Outputs (sgl-player/demo/assets)
  cv460_<album>.bin   460x460 RGB565, NP cover with the design's dark scrim baked in
  cv200_<album>.bin   200x200, album grid (SGL nearest-scales it to 130/100)
  cv64_<track>.bin     64x64,  list thumbnails
  home_<n>.bin        230x230 RGB565 home background per accent (scaled 2x at draw time)
  home_<n>_rgb888_low.bin  low channel bits that restore the home background to RGB888
  assets.h / asset_table.c
"""
import argparse
import json
import os
import subprocess
import tempfile

import numpy as np
from PIL import Image

ROOT = r"G:\sgl界面"
REF = os.path.join(ROOT, "ref460")
OUT = os.path.join(ROOT, "sgl-player", "demo", "assets")
CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROF = os.path.join(tempfile.gettempdir(), "sglassets")

SRC = [os.path.join(REF, "img_src", n) for n in
       ("dyn_00_60e1b027c4.jpg", "dyn_01_dfb39ebc79.jpg", "dyn_02_9927edf31e.jpg")]

# (slug, display name, source image, hue degrees)
ALBUMS = [
    ("afterglow", "afterglow", 0, 0),
    ("horizon",   "horizon",   1, 0),
    ("static",    "static",    2, 0),
    ("glassrain", "glass rain", 1, 150),
    ("sloworbit", "slow orbit", 2, 140),
    ("mist",      "雾中岛屿",   0, 200),
]
TRACK_ALBUM = [0, 0, 0, 1, 1, 2, 3, 4, 4, 5]
ACCENTS = ["#FA6800", "#D80073", "#1BA1E2", "#A4C400"]


def chrome_shot(html, w, h, name):
    tmp = os.path.join(tempfile.gettempdir(), "as_%s.html" % name)
    open(tmp, "w", encoding="utf-8").write(html)
    png = os.path.join(tempfile.gettempdir(), "as_%s.png" % name)
    if os.path.exists(png):
        os.remove(png)
    subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                    "--force-device-scale-factor=1", "--window-size=%d,%d" % (w, h),
                    "--user-data-dir=" + PROF + "_" + name,
                    "--screenshot=" + png, "--virtual-time-budget=3000",
                    "file:///" + tmp.replace("\\", "/")],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    return Image.open(png).convert("RGB")


def cover(name, src, hue):
    """Render one cover at 460x460 through Chrome so the hue matches the CSS."""
    url = "file:///" + src.replace("\\", "/")
    html = ("<!DOCTYPE html><html><head><meta charset='utf-8'><style>"
            "html,body{margin:0;padding:0;background:#000;overflow:hidden}"
            "#i{width:460px;height:460px;background:#000 url('%s') center/cover;"
            "filter:hue-rotate(%ddeg)}</style></head><body><div id='i'></div>"
            "</body></html>" % (url, hue))
    im = chrome_shot(html, 460, 460, "cv_" + name)
    if im.size != (460, 460):
        im = im.resize((460, 460), Image.LANCZOS)
    return im


def scrim(im):
    """Bake linear-gradient(#0008,#0000 18%,#0000 52%,#000e) over the cover."""
    a = np.asarray(im).astype(np.float32)
    h = a.shape[0]
    stops = [(0.00, 0.533), (0.18, 0.0), (0.52, 0.0), (1.00, 0.933)]
    alpha = np.zeros(h, dtype=np.float32)
    for i in range(len(stops) - 1):
        y0, a0 = stops[i]
        y1, a1 = stops[i + 1]
        i0, i1 = int(round(y0 * (h - 1))), int(round(y1 * (h - 1)))
        if i1 <= i0:
            alpha[i0] = a1
            continue
        alpha[i0:i1 + 1] = np.linspace(a0, a1, i1 - i0 + 1)
    a *= (1.0 - alpha)[:, None, None]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def rgb565(im):
    a = np.asarray(im.convert("RGB")).astype(np.uint16)
    v = ((a[:, :, 0] >> 3) << 11) | ((a[:, :, 1] >> 2) << 5) | (a[:, :, 2] >> 3)
    return v.astype("<u2").tobytes()


def home_bg(accent, name):
    html = ("<!DOCTYPE html><html><head><meta charset='utf-8'><style>"
            "html,body{margin:0;padding:0;background:#000;overflow:hidden}"
            ":root{--ac:%s}"
            "#s{width:230px;height:230px;"
            "background:radial-gradient(circle at 98%% 102%%,color-mix(in srgb,var(--ac) 60%%,transparent),#0000 60%%),"
            "radial-gradient(circle at 105%% -2%%,color-mix(in srgb,var(--ac) 20%%,#6020c0),#0000 50%%),"
            "linear-gradient(120deg,#0a0a0c,#04040a)}"
            "</style></head><body><div id='s'></div></body></html>" % accent)
    return chrome_shot(html, 230, 230, "home_" + name)


def make_home_assets():
    homes = []
    for i, accent in enumerate(ACCENTS):
        name = "home_%d" % i
        im = home_bg(accent, str(i))
        rgb = np.asarray(im)
        low = ((rgb[:, :, 0] & 7) << 5) | ((rgb[:, :, 1] & 3) << 3) | (rgb[:, :, 2] & 7)
        filename = name + ".bin"
        with open(os.path.join(OUT, filename), "wb") as f:
            f.write(rgb565(im))
        with open(os.path.join(OUT, name + "_rgb888_low.bin"), "wb") as f:
            f.write(low.tobytes())
        homes.append(("ASSET_HOME_%d" % i, filename, im.width, im.height, accent))
        print("  %-26s %dx%d RGB565 + RGB888 low bits" % (filename, *im.size))
    return homes


def main():
    os.makedirs(OUT, exist_ok=True)
    cv460, cv200, thumbs = [], [], []

    for i, (slug, disp, src_i, hue) in enumerate(ALBUMS):
        im = cover(slug, SRC[src_i], hue)
        big = scrim(im)
        fn = "cv460_%s.bin" % slug
        open(os.path.join(OUT, fn), "wb").write(rgb565(big))
        cv460.append(("ASSET_CV460_%d" % i, fn, 460, 460, disp))
        print("  %-26s 460x460 %d" % (fn, os.path.getsize(os.path.join(OUT, fn))))
        fn = "cv200_%s.bin" % slug
        open(os.path.join(OUT, fn), "wb").write(rgb565(im.resize((200, 200), Image.LANCZOS)))
        cv200.append(("ASSET_CV200_%d" % i, fn, 200, 200, disp))
        print("  %-26s 200x200 %d" % (fn, os.path.getsize(os.path.join(OUT, fn))))

    for t, alb in enumerate(TRACK_ALBUM):
        slug = ALBUMS[alb][0]
        src = os.path.join(OUT, "cv200_%s.bin" % slug)
        # a 64x64 thumbnail of the same art
        im = Image.open(os.path.join(REF, "img_src", os.path.basename(
            SRC[ALBUMS[alb][2]]))).convert("RGB")
        fn = "thumb_%02d.bin" % t
        open(os.path.join(OUT, fn), "wb").write(rgb565(im.resize((64, 64), Image.LANCZOS)))
        thumbs.append(("ASSET_THUMB_%d" % t, fn, 64, 64, "track %d" % t))
    print("  thumbs: 10 x 64x64")

    table = cv460 + cv200 + thumbs + make_home_assets()

    # ---- assets.h ------------------------------------------------------
    lines = ["/* auto-generated by tools/make_assets_v2.py - do not edit */",
             "#ifndef ASSETS_H", "#define ASSETS_H", "",
             "#include <sgl_core.h>", "#include <sgl_font.h>", "", "enum {"]
    for i, (nm, fn, w, h, note) in enumerate(table):
        lines.append("    %s = %d,   /* %s %dx%d %s */" % (nm, i, fn, w, h, note))
    lines += ["    ASSET_COUNT", "};", "",
              "typedef struct { const char *file; uint16_t w, h; } asset_info_t;",
              "extern const asset_info_t asset_table[ASSET_COUNT];", "",
              "/* load-on-demand cache: assets_set() keeps exactly the requested ids",
              " * resident, everything else is freed.  At most one 460x460 cover, one",
              " * 230x230 home background or six 200x200 covers are alive at a time. */",
              "void          assets_init(const char *dir);",
              "const sgl_pixmap_t *asset_use(int id);",
              "void          assets_set(const int *ids, int n);",
              "void          assets_clear(void);",
              "uint32_t      assets_loaded_bytes(void);", ""]
    for size in [14, 15, 16, 17, 18, 20, 22, 24, 26, 28, 30, 32, 36, 44, 46, 48, 50, 52]:
        lines.append("extern const sgl_font_t font%d;" % size)
    for size in [16, 22, 24, 28, 32, 36, 44, 46, 48]:
        lines.append("extern const sgl_font_t font%dc;   /* CJK companion */" % size)
    lines += ["extern const sgl_font_t font20b;",
              "extern const sgl_font_t font22b;",
              "extern const sgl_font_t font170d;", "", "#endif /* ASSETS_H */", ""]
    open(os.path.join(OUT, "assets.h"), "w", encoding="utf-8").write("\n".join(lines))

    # ---- asset_table.c -------------------------------------------------
    lines = ["/* auto-generated by tools/make_assets_v2.py - do not edit */",
             "#include \"assets.h\"", "", "const asset_info_t asset_table[ASSET_COUNT] = {"]
    for nm, fn, w, h, note in table:
        lines.append('    [%s] = { "%s", %d, %d },' % (nm, fn, w, h))
    lines += ["};", ""]
    open(os.path.join(OUT, "asset_table.c"), "w", encoding="utf-8").write("\n".join(lines))

    total = sum(os.path.getsize(os.path.join(OUT, t[1])) for t in table)
    print("total asset bytes: %d (%.2f MB)" % (total, total / 1048576.0))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--home-only", action="store_true", help="rebuild just the home backgrounds")
    if parser.parse_args().home_only:
        make_home_assets()
    else:
        main()

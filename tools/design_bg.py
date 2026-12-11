# -*- coding: utf-8 -*-
"""Render text-free / state-free backgrounds + extract cover art for the 460x460 UI set."""
import base64
import json
import os
import re
import subprocess
import sys
import tempfile

ROOT = r"G:\sgl界面"
DESIGN = os.path.join(ROOT, "design_extract")
OUT = os.path.join(ROOT, "ref460")
CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROFILE_ROOT = os.path.join(tempfile.gettempdir(), "sglprobe")

# per screen: elements at y >= HIDE_Y are removed (content / live-drawn widgets),
# except rects listed in KEEP (static chrome such as the scrollbar track).
HIDE_Y = {"t3": 104, "t4": 90, "t5": 100, "t6": 88, "t7": 80, "t8": 84}
KEEP = {"t3": [(454, 104, 4, 352)]}
# explicit rects to remove (x, y, w, h)
HIDE_RECT = {
    "t2": [(60, 436, 330, 3), (60, 436, 125, 3), (28, 428, 404, 19)],
    "t2b": [(28, 404, 404, 4), (28, 404, 154, 4), (182, 391, 10, 30), (202, 202, 56, 56)],
    "t2c": [(372, 84, 56, 336)],
    "t2d": [(60, 436, 330, 3), (60, 436, 125, 3), (28, 428, 404, 19)],
}

PROBE_HEAD = r"""
<script>
(function () {
  var HIDE_Y = __HIDE_Y__, KEEP = __KEEP__, HIDE_RECT = __HIDE_RECT__;
  var tries = 0;

  function near(a, b) { return Math.abs(a - b) <= 2; }
  function inList(r, list) {
    for (var i = 0; i < list.length; i++) {
      var k = list[i];
      if (near(r.x, k[0]) && near(r.y, k[1]) && near(r.w, k[2]) && near(r.h, k[3])) return true;
    }
    return false;
  }
  function board() {
    var s = document.querySelector('.s');
    if (!s) return null;
    var r = s.getBoundingClientRect();
    return (r.width >= 400 && r.height >= 400) ? s : null;
  }
  function ownText(el) {
    var t = '';
    for (var i = 0; i < el.childNodes.length; i++) {
      if (el.childNodes[i].nodeType === 3) t += el.childNodes[i].nodeValue;
    }
    return t.replace(/\s+/g, ' ').trim();
  }
  function attempt() {
    if (++tries > 300) return;
    var s = board();
    if (!s) { setTimeout(attempt, 60); return; }
    run(s);
  }
  setTimeout(attempt, 60);

  function run(s) {
    var base = s.getBoundingClientRect();
    if (base.width < 400) { setTimeout(attempt, 60); return; }
    var out = [];
    var all = s.querySelectorAll('*');
    for (var i = 0; i < all.length; i++) {
      var el = all[i];
      var r = el.getBoundingClientRect();
      var cs = getComputedStyle(el);
      var rec = {
        tag: el.tagName.toLowerCase(), cls: (typeof el.className === 'string' ? el.className : ''),
        text: ownText(el),
        x: Math.round((r.left - base.left) * 10) / 10,
        y: Math.round((r.top - base.top) * 10) / 10,
        w: Math.round(r.width * 10) / 10,
        h: Math.round(r.height * 10) / 10,
        color: cs.color, bg: cs.backgroundColor, bgi: cs.backgroundImage,
        font: cs.fontSize + '/' + cs.fontWeight + ' ' + cs.fontFamily.split(',')[0],
        ls: cs.letterSpacing, lh: cs.lineHeight, align: cs.textAlign,
        radius: cs.borderRadius, border: cs.borderTopWidth + ' ' + cs.borderTopStyle + ' ' + cs.borderTopColor,
        shadow: cs.boxShadow, shadowText: cs.textShadow,
        src: el.tagName === 'IMG' ? String(el.src) : ''
      };
      out.push(rec);

      var hide = false;
      if (rec.text && rec.y >= 34) hide = true;                       /* live drawn text */
      if (HIDE_Y !== null && rec.y >= HIDE_Y && !inList(rec, KEEP)) hide = true;
      if (inList(rec, HIDE_RECT)) hide = true;
      if (hide) el.style.visibility = 'hidden';
    }
    var holder = document.createElement('pre');
    holder.id = 'SGL_LAYOUT_JSON';
    holder.textContent = JSON.stringify({ board: { w: base.width, h: base.height }, els: out });
    document.body.appendChild(holder);
  }
})();
</script>
"""


def make_probe(key, src):
    html = open(src, "r", encoding="utf-8", errors="replace").read()
    head = (PROBE_HEAD
            .replace("__HIDE_Y__", json.dumps(HIDE_Y.get(key)))
            .replace("__KEEP__", json.dumps(KEEP.get(key, [])))
            .replace("__HIDE_RECT__", json.dumps(HIDE_RECT.get(key, []))))
    html = html.replace("</head>", head + "</head>", 1)
    dst = os.path.join(tempfile.gettempdir(), "probe2_%s.html" % key)
    open(dst, "w", encoding="utf-8", errors="replace").write(html)
    return dst


def chrome(args):
    subprocess.run([CHROME] + args, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, check=False)


SCREENS = [
    ("t1", "doc_24.html"), ("t2", "doc_25.html"), ("t3", "doc_26.html"),
    ("t4", "doc_27.html"), ("t5", "doc_28.html"), ("t6", "doc_29.html"),
    ("t7", "doc_30.html"), ("t8", "doc_31.html"), ("t2b", "doc_32.html"),
    ("t2c", "doc_33.html"), ("t2d", "doc_34.html"),
]


def process(key, doc):
    probe = make_probe(key, os.path.join(DESIGN, doc))
    prof = os.path.join(PROFILE_ROOT, "b" + key)
    png = os.path.join(OUT, "bg_%s.png" % key)
    dump = os.path.join(OUT, "dom2_%s.html" % key)
    chrome(["--headless=new", "--disable-gpu", "--hide-scrollbars",
            "--force-device-scale-factor=1", "--user-data-dir=" + prof,
            "--screenshot=" + png, "--window-size=460,460",
            "--virtual-time-budget=8000", "file:///" + probe.replace("\\", "/")])
    with open(dump, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu",
                        "--user-data-dir=" + prof + "d", "--dump-dom",
                        "--virtual-time-budget=8000", "file:///" + probe.replace("\\", "/")],
                       stdout=f, stderr=subprocess.DEVNULL, check=False)
    html = open(dump, "r", encoding="utf-8", errors="replace").read()
    m = re.search(r'<pre id="SGL_LAYOUT_JSON">(.*?)</pre>', html, re.S)
    data = json.loads(m.group(1).replace("&quot;", '"').replace("&amp;", "&")
                      .replace("&lt;", "<").replace("&gt;", ">"))
    json.dump(data, open(os.path.join(OUT, "layout_%s.json" % key), "w", encoding="utf-8"),
              ensure_ascii=False, indent=1)
    print("  %-3s bg=%s" % (key, os.path.basename(png)))


def extract_images(key):
    """Save every <img> data URI of a rendered page, in DOM order."""
    html = open(os.path.join(OUT, "dom2_%s.html" % key), "r", encoding="utf-8",
                errors="replace").read()
    img_dir = os.path.join(OUT, "img")
    os.makedirs(img_dir, exist_ok=True)
    srcs = re.findall(r'<img[^>]+src="data:image/(\w+);base64,([A-Za-z0-9+/=]+)"', html)
    for i, (kind, b64) in enumerate(srcs):
        path = os.path.join(img_dir, "%s_%02d.%s" % (key, i, "jpg" if kind == "jpeg" else kind))
        with open(path, "wb") as f:
            f.write(base64.b64decode(b64))
        print("    img", os.path.basename(path), os.path.getsize(path))


if __name__ == "__main__":
    only = sys.argv[1:] if len(sys.argv) > 1 else None
    for key, doc in SCREENS:
        if only and key not in only:
            continue
        print("processing", key)
        process(key, doc)
        extract_images(key)

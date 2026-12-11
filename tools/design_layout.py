# -*- coding: utf-8 -*-
"""Extract layout + text-free background renders from the 460x460 design docs.

For each doc_XX.html:
  * injects a probe script that (a) records every element's box + computed style
    inside the 460x460 board, (b) hides pure-text leaves below the status bar so
    the screenshot is the "chrome" background, (c) exposes the JSON in the DOM
  * screenshot  -> ref460/bg_XX.png        (background without dynamic text)
  * dump-dom    -> ref460/layout_XX.json   (boxes, colors, fonts, texts)
  * css         -> ref460/css_XX.css       (design stylesheet, for reference)
"""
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

PROBE = r"""
<script>
(function () {
  var tries = 0;

  function board() {
    var s = document.querySelector('.s');
    if (!s) return null;
    var r = s.getBoundingClientRect();
    return (r.width >= 400 && r.height >= 400) ? s : null;
  }

  function attempt() {
    if (++tries > 240) return;
    var s = board();
    if (s) { run(s); return; }
    setTimeout(attempt, 60);
  }
  setTimeout(attempt, 60);

  function ownText(el) {
    var t = '';
    for (var i = 0; i < el.childNodes.length; i++) {
      var n = el.childNodes[i];
      if (n.nodeType === 3) t += n.nodeValue;
    }
    return t.replace(/\s+/g, ' ').trim();
  }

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
        tag: el.tagName.toLowerCase(),
        cls: el.className || '',
        text: ownText(el),
        full: (el.textContent || '').replace(/\s+/g, ' ').trim(),
        x: Math.round((r.left - base.left) * 10) / 10,
        y: Math.round((r.top - base.top) * 10) / 10,
        w: Math.round(r.width * 10) / 10,
        h: Math.round(r.height * 10) / 10,
        color: cs.color,
        bg: cs.backgroundColor,
        bgi: cs.backgroundImage,
        font: cs.fontSize + '/' + cs.fontWeight + ' ' + cs.fontFamily.split(',')[0],
        ls: cs.letterSpacing,
        lh: cs.lineHeight,
        align: cs.textAlign,
        opacity: cs.opacity,
        radius: cs.borderRadius,
        border: cs.borderTopWidth + ' ' + cs.borderTopStyle + ' ' + cs.borderTopColor,
        shadow: cs.boxShadow,
        transform: cs.transform,
        shadowText: cs.textShadow
      };
      out.push(rec);
      var isLeafText = (el.children.length === 0 && rec.text.length > 0);
      if (isLeafText && rec.y >= 34) {
        el.style.visibility = 'hidden';
      }
    }
    var holder = document.createElement('pre');
    holder.id = 'SGL_LAYOUT_JSON';
    holder.textContent = JSON.stringify({ board: { w: base.width, h: base.height }, els: out });
    document.body.appendChild(holder);
  }
})();
</script>
"""


def build_probe(src_path, dst_path):
    html = open(src_path, "r", encoding="utf-8", errors="replace").read()
    html = html.replace("</head>", PROBE + "</head>", 1)
    open(dst_path, "w", encoding="utf-8", errors="replace").write(html)


def run_chrome(args):
    subprocess.run([CHROME] + args, check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def extract_css(src_path, dst_path):
    html = open(src_path, "r", encoding="utf-8", errors="replace").read()
    chunks = re.findall(r"<style[^>]*>(.*?)</style>", html, re.S)
    css = "\n\n/* ---- */\n\n".join(c.strip() for c in chunks if ".s{" in c or ".s {" in c)
    open(dst_path, "w", encoding="utf-8").write(css)
    return css


def process(key, doc):
    os.makedirs(OUT, exist_ok=True)
    src = os.path.join(DESIGN, doc)
    probe = os.path.join(tempfile.gettempdir(), "probe_%s.html" % key)
    build_probe(src, probe)
    extract_css(src, os.path.join(OUT, "css_%s.css" % key))

    prof = os.path.join(PROFILE_ROOT, key)
    png = os.path.join(OUT, "bg_%s.png" % key)
    dump = os.path.join(OUT, "dom_%s.html" % key)

    run_chrome(["--headless=new", "--disable-gpu", "--hide-scrollbars",
                "--force-device-scale-factor=1",
                "--user-data-dir=" + prof,
                "--screenshot=" + png, "--window-size=460,460",
                "--virtual-time-budget=8000", "file:///" + probe.replace("\\", "/")])
    with open(dump, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu",
                        "--user-data-dir=" + prof + "2",
                        "--dump-dom", "--virtual-time-budget=8000",
                        "file:///" + probe.replace("\\", "/")],
                       stdout=f, stderr=subprocess.DEVNULL, check=False)

    html = open(dump, "r", encoding="utf-8", errors="replace").read()
    m = re.search(r'<pre id="SGL_LAYOUT_JSON">(.*?)</pre>', html, re.S)
    if not m:
        print("  !! no layout json for", key)
        return None
    data = json.loads(m.group(1)
                      .replace("&quot;", '"').replace("&amp;", "&")
                      .replace("&lt;", "<").replace("&gt;", ">"))
    json.dump(data, open(os.path.join(OUT, "layout_%s.json" % key), "w", encoding="utf-8"),
              ensure_ascii=False, indent=1)
    texts = [e for e in data["els"] if e["text"] and e["y"] >= 34]
    print("  %-4s elements=%3d texts=%2d  bg=%s" %
          (key, len(data["els"]), len(texts), os.path.basename(png)))
    return data


SCREENS = [
    ("t1", "doc_24.html"), ("t2", "doc_25.html"), ("t3", "doc_26.html"),
    ("t4", "doc_27.html"), ("t5", "doc_28.html"), ("t6", "doc_29.html"),
    ("t7", "doc_30.html"), ("t8", "doc_31.html"), ("t2b", "doc_32.html"),
    ("t2c", "doc_33.html"), ("t2d", "doc_34.html"),
]

if __name__ == "__main__":
    only = sys.argv[1:] if len(sys.argv) > 1 else None
    for key, doc in SCREENS:
        if only and key not in only:
            continue
        print("processing", key, doc)
        process(key, doc)

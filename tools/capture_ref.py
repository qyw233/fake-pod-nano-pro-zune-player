# -*- coding: utf-8 -*-
"""Capture every static reference page: settled DOM + 460x460 screenshot + body markup."""
import os
import re
import subprocess
import sys

ROOT = r"G:\sgl界面\ref460\pages"
CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROF = os.path.join(os.environ["TEMP"], "sglstat")
OUT = os.path.join(ROOT, "dom")
os.makedirs(OUT, exist_ok=True)


def run(name):
    src = os.path.join(ROOT, name + ".html")
    url = "file:///" + src.replace("\\", "/")
    png = os.path.join(ROOT, name + ".png")
    dom = os.path.join(OUT, name + ".dom.html")
    base = ["--headless=new", "--disable-gpu", "--hide-scrollbars",
            "--force-device-scale-factor=1", "--window-size=460,460",
            "--virtual-time-budget=9000", url]
    subprocess.run([CHROME, "--user-data-dir=" + PROF + name] + base +
                   ["--screenshot=" + png], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with open(dom, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--user-data-dir=" + PROF + name + "d"] + base +
                       ["--dump-dom"], stdout=f, stderr=subprocess.DEVNULL, check=False)
    t = open(dom, encoding="utf-8", errors="replace").read()
    m = re.search(r'<body[^>]*>(.*)</body>', t, re.S)
    body = m.group(1) if m else ""
    # keep only the screen root
    i = body.find('<div class="s"')
    j = body.rfind('</div></div></div>')
    if i >= 0:
        body = body[i:]
    open(os.path.join(OUT, name + ".body.html"), "w", encoding="utf-8").write(body)
    sty = re.findall(r"<style[^>]*>(.*?)</style>", t, re.S)
    css = max(sty, key=len) if sty else ""
    open(os.path.join(OUT, name + ".css"), "w", encoding="utf-8").write(css)
    print("%-4s body=%6d css=%6d png=%s" % (name, len(body), len(css),
                                            os.path.getsize(png) if os.path.exists(png) else "-"))


if __name__ == "__main__":
    for n in (sys.argv[1:] or ["p%02d" % i for i in range(1, 16)]):
        run(n)

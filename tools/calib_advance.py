# -*- coding: utf-8 -*-
"""Calibrate: compare Chrome HTML span advances vs SVG textLength vs the design render."""
import os
import re
import subprocess
import tempfile

CHROME = r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"
PROF = os.path.join(tempfile.gettempdir(), "fcal")

HTML = """<!DOCTYPE html><html><head><meta charset="utf-8">
<style>html,body{margin:0;background:#000}
.a{position:absolute;top:10px;left:20px;font:300 46px 'Segoe UI';color:#fff;letter-spacing:-1.5px;white-space:pre}
.b{position:absolute;top:90px;left:20px;font:300 46px 'Segoe UI';color:#fff;white-space:pre}
</style></head><body>
<div class="a" id="a">afterglow</div>
<div class="b" id="b">afterglow</div>
<pre id="OUT"></pre>
<script>
window.addEventListener('load', function(){
  setTimeout(function(){
    var a=document.getElementById('a'), b=document.getElementById('b');
    var res={a_rect:a.getBoundingClientRect().width, b_rect:b.getBoundingClientRect().width,
             a_canvas:document.createElement('canvas').getContext('2d')};
    var c=document.createElement('canvas').getContext('2d');
    c.font="300 46px 'Segoe UI'";
    var out={a_width:a.getBoundingClientRect().width, b_width:b.getBoundingClientRect().width,
             canvas_a:c.measureText('afterglow').width,
             canvas_ls:null};
    document.getElementById('OUT').textContent=JSON.stringify(out);
  },100);
});
</script></body></html>"""

if __name__ == "__main__":
    tmp = os.path.join(tempfile.gettempdir(), "fcal.html")
    open(tmp, "w", encoding="utf-8").write(HTML)
    url = "file:///" + tmp.replace("\\", "/")
    dump = os.path.join(tempfile.gettempdir(), "fcal.dom")
    with open(dump, "w", encoding="utf-8", errors="replace") as f:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--user-data-dir=" + PROF,
                        "--dump-dom", "--virtual-time-budget=3000", url],
                       stdout=f, stderr=subprocess.DEVNULL, check=False)
    dom = open(dump, encoding="utf-8", errors="replace").read()
    m = re.search(r'<pre id="OUT">(.*?)</pre>', dom, re.S)
    print(m.group(1) if m else "no out")

    png = os.path.join(tempfile.gettempdir(), "fcal.png")
    subprocess.run([CHROME, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                    "--force-device-scale-factor=1", "--user-data-dir=" + PROF + "2",
                    "--screenshot=" + png, "--window-size=400,160",
                    "--virtual-time-budget=3000", url],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    import numpy as np
    from PIL import Image
    img = np.asarray(Image.open(png).convert("L"))
    for name, y0, y1 in (("with ls", 0, 80), ("no ls", 80, 160)):
        ys, xs = np.where(img[y0:y1] > 10)
        print(name, "ink", xs.min(), xs.max(), "width", xs.max() - xs.min() + 1)

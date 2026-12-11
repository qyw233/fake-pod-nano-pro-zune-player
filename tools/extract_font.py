import base64, re, os

dom = r"G:\sgl界面\design_extract\t2_dom.html"
s = open(dom, encoding="utf-8", errors="replace").read()
styles = re.findall(r"<style[^>]*>(.*?)</style>", s, re.S)
css = max(styles, key=len)

faces = re.findall(r"@font-face\s*\{(.*?)\}", css, re.S)
print("font-face blocks:", len(faces))
chosen = None
for f in faces:
    fam = re.search(r"font-family:\s*'([^']+)'", f)
    wt = re.search(r"font-weight:\s*(\d+)", f)
    ur = re.search(r"unicode-range:\s*([^;]+)", f)
    src = re.search(r"src:\s*url\(\"data:font/woff2;base64,([A-Za-z0-9+/=]+)\"", f)
    fam = fam.group(1) if fam else "?"
    wt = wt.group(1) if wt else "?"
    ur = (ur.group(1).strip()[:70] if ur else "-")
    print(f"{fam} w{wt} len={len(src.group(1)) if src else 0} range={ur}")
    if chosen is None and fam == "Open Sans" and wt == "300" and ur.startswith("U+0000-00FF"):
        chosen = src.group(1)

if chosen:
    raw = base64.b64decode(chosen)
    out = r"G:\sgl界面\design_extract\opensans_light.woff2"
    open(out, "wb").write(raw)
    print("saved", out, len(raw))

from PIL import ImageFont
try:
    ft = ImageFont.truetype(out, 44)
    print("Pillow loaded woff2:", ft.getname(), ft.getmetrics())
except Exception as e:
    print("Pillow woff2 load failed:", e)

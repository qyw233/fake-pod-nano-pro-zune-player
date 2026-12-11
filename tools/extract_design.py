import base64, gzip, io, json, os, re, sys

src = r"G:\download\MP3 播放器 UI · 240×320.html"
out_dir = r"G:\sgl界面\design_extract"
os.makedirs(out_dir, exist_ok=True)

data = open(src, "r", encoding="utf-8", errors="replace").read()
print("file chars:", len(data))

pat = re.compile(r'"mime":"text/html","compressed":true,"data":"([A-Za-z0-9+/=]+)"')
blobs = pat.findall(data)
print("blobs:", len(blobs))

index = []
for i, b in enumerate(blobs):
    try:
        raw = gzip.decompress(base64.b64decode(b))
    except Exception as e:
        print(i, "decode fail", e)
        continue
    try:
        html = raw.decode("utf-8", errors="replace")
    except Exception:
        html = ""
    title = ""
    m = re.search(r"<title>(.*?)</title>", html, re.S)
    if m:
        title = m.group(1).strip()
    has460 = "460" in html
    fn = os.path.join(out_dir, f"doc_{i:02d}.html")
    open(fn, "w", encoding="utf-8").write(html)
    index.append({"i": i, "title": title, "len": len(html), "has460": has460, "file": fn})
    print(f"{i:02d} len={len(html):7d} 460={has460} title={title!r}")

json.dump(index, open(os.path.join(out_dir, "index.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=1)

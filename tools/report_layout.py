# -*- coding: utf-8 -*-
"""Human-readable dump of one extracted screen layout."""
import json
import re
import sys

KEY = sys.argv[1] if len(sys.argv) > 1 else "t1"
D = json.load(open(r"G:\sgl界面\ref460\layout_%s.json" % KEY, encoding="utf-8"))


def col(v):
    m = re.findall(r"[\d.]+", v or "")
    if not m:
        return v
    if len(m) == 3:
        return "#%02X%02X%02X" % tuple(int(float(x)) for x in m)
    if len(m) == 4:
        return "#%02X%02X%02X@%s" % (int(float(m[0])), int(float(m[1])), int(float(m[2])), m[3])
    return v


def grad(v):
    if not v or v == "none":
        return ""
    v = re.sub(r"\s+", " ", v)
    return v


print("=" * 100)
print(KEY, D["board"])
print("=" * 100)
for e in D["els"]:
    if e["tag"] in ("path", "svg"):
        continue
    bg = col(e["bg"])
    bits = []
    if e["text"]:
        bits.append("TEXT %r" % e["text"])
    if bg not in ("rgba(0, 0, 0, 0)", "transparent"):
        bits.append("bg=%s" % bg)
    if e["bgi"] != "none":
        bits.append("bgi=%s" % grad(e["bgi"]))
    if e["radius"] != "0px":
        bits.append("r=%s" % e["radius"])
    if e["border"] and not e["border"].startswith("0px none"):
        bits.append("border=%s" % e["border"])
    if e["shadow"] != "none":
        bits.append("shadow=%s" % e["shadow"])
    if e["transform"] != "none":
        bits.append("xform=%s" % e["transform"])
    if e["shadowText"] != "none":
        bits.append("textshadow=%s" % e["shadowText"])
    print("%4.0f,%3.0f %3.0fx%3.0f %-4s %-6s %-26s fs/%-16s ls=%-8s lh=%-6s col=%-14s %s" % (
        e["x"], e["y"], e["w"], e["h"], e["tag"], e["cls"][:6] if isinstance(e["cls"], str) else "svg",
        (e["text"] or e["full"])[:26], e["font"].split(" ")[0],
        e["ls"], e["lh"][:6], col(e["color"]), " ".join(bits)))

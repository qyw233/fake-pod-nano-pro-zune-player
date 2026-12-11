# -*- coding: utf-8 -*-
"""Show svg / shape elements of a screen layout."""
import json
import re
import sys

KEY = sys.argv[1]
D = json.load(open(r"G:\sgl界面\ref460\layout_%s.json" % KEY, encoding="utf-8"))


def col(v):
    m = re.findall(r"[\d.]+", v or "")
    if len(m) == 4:
        return "#%02X%02X%02X@%s" % (int(float(m[0])), int(float(m[1])), int(float(m[2])), m[3])
    if len(m) == 3:
        return "#%02X%02X%02X" % tuple(int(float(x)) for x in m)
    return v


for i, e in enumerate(D["els"]):
    if e["tag"] in ("svg", "path", "i", "circle", "rect", "line", "polygon", "img"):
        print("%2d %4.0f,%3.0f %3.0fx%3.0f %-6s fill=%-16s stroke=%s cls=%s" % (
            i, e["x"], e["y"], e["w"], e["h"], e["tag"], col(e["bg"]), e["border"],
            e["cls"] if isinstance(e["cls"], str) else ""))

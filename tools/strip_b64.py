# -*- coding: utf-8 -*-
"""Print the non-base64 markup of a design doc for inspection."""
import re, sys, os

path = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 else None
s = open(path, "r", encoding="utf-8", errors="replace").read()

# replace long base64 runs / data URIs with placeholders
s = re.sub(r'data:image/[a-z+]+;base64,[A-Za-z0-9+/=\s]{80,}', 'data:IMAGE', s)
s = re.sub(r'[A-Za-z0-9+/=]{200,}', 'B64', s)
s = re.sub(r'>\s+<', '>\n<', s)

if out:
    open(out, "w", encoding="utf-8").write(s)
    print("wrote", out, len(s))
else:
    print(s[:20000])

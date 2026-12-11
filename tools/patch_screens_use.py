import re

p = r"G:\sgl界面\sgl-player\demo\screens.c"
s = open(p, encoding="utf-8").read()
for name in ["ASSET_BG_MENU", "ASSET_BG_NP", "ASSET_BG_CTRL", "ASSET_BG_VOL", "ASSET_BG_LYR"]:
    s = s.replace("asset_pixmap(%s)" % name, "asset_use(%s)" % name)
open(p, "w", encoding="utf-8").write(s)
print("patched screens.c")

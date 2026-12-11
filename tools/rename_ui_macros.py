import glob
import re

for p in glob.glob(r"G:\sgl界面\sgl-player\demo\*.c") + glob.glob(r"G:\sgl界面\sgl-player\demo\*.h"):
    s = open(p, encoding="utf-8").read()
    o = s
    s = s.replace("#ifndef UI_H\n#define UI_H", "#ifndef UI_DRAW_H\n#define UI_DRAW_H")
    s = s.replace("#endif /* UI_H */", "#endif /* UI_DRAW_H */")
    s = re.sub(r"\bUI_W\b", "SCR_W", s)
    s = re.sub(r"\bUI_H\b", "SCR_H", s)
    if s != o:
        open(p, "w", encoding="utf-8").write(s)
        print("patched", p)

p='pages.c'
t=open(p,encoding='utf-8').read()
t=t.replace("        ui_fill(s, a, 64, 437, 310, 3, TRACKLINE);\n        ui_fill(s, a, 64, 437, 310 * pl_position_ms() / dur, 3, ui_accent());\n        ui_fill(s, a, 64 + 310 * pl_position_ms() / dur - 5, 425, 10, 30, C_WHITE);\n\n        fmt_mmss(buf, sizeof(buf), t->dur - M.t_ms / 1000);\n        ui_text_right(s, a, 432, 428, 20, F(14), C_SUB, buf, 0.0f);\n        slider_add(SL_PG, 28, 420, 404, 30, 0);",
"        ui_fill(s, a, 64, 437, 310, 3, TRACKLINE);\n        ui_fill(s, a, 64, 437, 310 * pl_position_ms() / dur, 3, ui_accent());\n\n        fmt_mmss(buf, sizeof(buf), t->dur - M.t_ms / 1000);\n        ui_text_right(s, a, 432, 428, 20, F(14), C_SUB, buf, 0.0f);\n        /* the immersive row is display-only: seeking lives in the control layer */")
open(p,'w',encoding='utf-8').write(t)
print('ok', 'display-only' in t)

p='pages.c'
t=open(p,encoding='utf-8').read()
t=t.replace("    header(s, a, ALB[album].name);\n    hit_clip_set(top, 460);","    header(s, a, ALB[album].name);")
t=t.replace("    content = n * 72;\n    scroll = app_scroll_clamp(top, 460, content);","    content = n * 72;\n    hit_clip_set(top, 460);\n    scroll = app_scroll_clamp(top, 460, content);")
open(p,'w',encoding='utf-8').write(t)
print('hit_clip count',t.count('hit_clip_set'))

p='pages.c'; t=open(p,encoding='utf-8').read()
# home
t=t.replace("    ui_blit(s, a, 0, 0, 460, 460, asset_use(ASSET_HOME_0 + M.accent));\n    status_bar(s, a);",
            "    ui_blit(s, a, 0, 0, 460, 460, asset_use(ASSET_HOME_0 + M.accent));\n    status_bar(s, a);\n    ui_clip(0, top, 460, 460 - top);")
t=t.replace("    scrollbar(s, a, top, 460, content, scroll);\n}\n\n/* ================================================================= MUSIC */",
            "    ui_clip_off();\n    scrollbar(s, a, top, 460, content, scroll);\n}\n\n/* ================================================================= MUSIC */")
# music
t=t.replace("    hit_clip_set(top, 460);\n    if (M.tab == 0) {","    hit_clip_set(top, 460);\n    ui_clip(0, top, 460, 460 - top);\n    if (M.tab == 0) {")
t=t.replace("    (void)H;\n    scrollbar(s, a, top, 460, content, scroll);","    ui_clip_off();\n    (void)H;\n    scrollbar(s, a, top, 460, content, scroll);")
# album
t=t.replace("    content = n * 72;\n    hit_clip_set(top, 460);","    content = n * 72;\n    hit_clip_set(top, 460);\n    ui_clip(0, top, 460, 460 - top);")
t=t.replace("        hit_add(A_TRACK, t->id, CTX_ALBUM + album, 0, y, 460, 72);\n    }\n    scrollbar(s, a, top, 460, content, scroll);",
            "        hit_add(A_TRACK, t->id, CTX_ALBUM + album, 0, y, 460, 72);\n    }\n    ui_clip_off();\n    scrollbar(s, a, top, 460, content, scroll);")
# artist
t=t.replace("    header(s, a, name);\n    hit_clip_set(92, 460);","    header(s, a, name);\n    hit_clip_set(92, 460);\n    ui_clip(0, 92, 460, 368);")
t=t.replace("        hit_add(A_TRACK, t->id, CTX_ARTIST + artist, 0, ry, 460, 88);\n    }\n    scrollbar(s, a, 92, 460, content, scroll);",
            "        hit_add(A_TRACK, t->id, CTX_ARTIST + artist, 0, ry, 460, 88);\n    }\n    ui_clip_off();\n    scrollbar(s, a, 92, 460, content, scroll);")
# files
t=t.replace("    header(s, a, (M.path_n > 0) ? dir->name : \"files\");\n    hit_clip_set(top, bottom);",
            "    header(s, a, (M.path_n > 0) ? dir->name : \"files\");\n    hit_clip_set(top, bottom);\n    ui_clip(0, top, 460, bottom - top);")
t=t.replace("    if (nsel) {\n        hit_clip_set(0, 460);","    ui_clip_off();\n    if (nsel) {\n        hit_clip_set(0, 460);")
# settings
t=t.replace("    header(s, a, \"settings\");\n    hit_clip_set(top, 460);","    header(s, a, \"settings\");\n    hit_clip_set(top, 460);\n    ui_clip(0, top, 460, 460 - top);")
t=t.replace("        hit_add(A_ACCENT, i, 0, cx - 6, y + 46, 56, 56);\n    }\n    scrollbar(s, a, top, 460, content, scroll);",
            "        hit_add(A_ACCENT, i, 0, cx - 6, y + 46, 56, 56);\n    }\n    ui_clip_off();\n    scrollbar(s, a, top, 460, content, scroll);")
open(p,'w',encoding='utf-8').write(t)
print('ui_clip', t.count('ui_clip('), 'off', t.count('ui_clip_off'))

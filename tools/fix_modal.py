p='app.c'
t=open(p,encoding='utf-8').read()
t=t.replace("    bool     active;\n    int      x0, y0, x, y;","    bool     active, modal;\n    int      x0, y0, x, y;")
t=t.replace("    if (s_dlg || s_hud) s_g.scrollable = false;","    if (s_dlg || s_hud) {\n        s_g.scrollable = false;\n        s_g.modal = true;\n    }")
t=t.replace('''    if (s_g.sl >= 0) {
        s_g.sl = -1;
        mark_dirty();
        return;
    }
    if (s_g.consumed) {''','''    if (s_g.sl >= 0) {
        s_g.sl = -1;
        mark_dirty();
        return;
    }
    if (s_g.modal) {
        /* the HUD / dialog swallows everything except its own taps */
        if (!s_g.moved && s_g.hit >= 0)
            do_action(s_hits[s_g.hit].act, s_hits[s_g.hit].a1, s_hits[s_g.hit].a2);
        return;
    }
    if (s_g.consumed) {''')
open(p,'w',encoding='utf-8').write(t)
print('modal' in t)

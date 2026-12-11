p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('''    { T_SWIPE, 400, 300, 400, 160, 260, "15_np_edge_volume" },
    { T_SWIPE, 240, 200, 240, 340, 220, "16_np_swipe_down" },''','''    { T_SWIPE, 400, 300, 400, 160, 260, "15_np_edge_volume" },
    { T_TAP,   240, 240, 240, 240,  70, "15b_hud_close" },
    { T_SWIPE, 240, 200, 240, 340, 220, "16_np_swipe_down" },''')
open(p,'w',encoding='utf-8').write(t)
print('ok')

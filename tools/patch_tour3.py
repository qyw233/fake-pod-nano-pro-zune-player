p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('''    { T_SWIPE, 100,  80, 330,  80, 220, "13_tab_back_songs" },
    { T_SWIPE, 100, 300, 330, 300, 220, "14_back_home" },
    { T_WAIT,    0,   0,   0,   0, 420, "15_done" },''','''    { T_SWIPE, 100,  80, 330,  80, 220, "13_tab_to_albums" },
    { T_SWIPE, 100,  80, 330,  80, 220, "14_tab_to_songs" },
    { T_SWIPE, 100, 300, 330, 300, 220, "15_back_home" },
    { T_WAIT,    0,   0,   0,   0, 420, "16_done" },''')
open(p,'w',encoding='utf-8').write(t)
print('ok')

p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('''    { T_TAP,   120, 160, 120, 160,  70, "01_home_music" },
    { T_SWIPE, 240, 340, 240, 150, 200, "02_music_scroll" },''','''    { T_TAP,   120, 160, 120, 160,  70, "01_home_music" },
    { T_TAP,   290,  55, 290,  55,  70, "01b_tab_albums" },
    { T_TAP,   120,  55, 120,  55,  70, "01c_tab_songs" },
    { T_SWIPE, 240, 340, 240, 150, 200, "02_music_scroll" },''')
open(p,'w',encoding='utf-8').write(t)
print('ok')

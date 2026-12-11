p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('    { T_TAP,   120,  55, 120,  55,  70, "01c_tab_songs" },','    { T_SWIPE,  60,  55, 240,  55, 200, "01c_swipe_back_songs" },')
open(p,'w',encoding='utf-8').write(t)
print('ok')

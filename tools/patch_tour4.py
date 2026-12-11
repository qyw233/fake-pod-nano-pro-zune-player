p='tour.c'
t=open(p,encoding='utf-8').read()
# main tour: add a right-edge volume drag on NP after closing the HUD
t=t.replace('''    { T_SWIPE, 240, 200, 240, 340, 220, "15_np_swipe_down" },''','''    { T_SWIPE, 400, 300, 400, 160, 260, "15_np_edge_volume" },
    { T_SWIPE, 240, 200, 240, 340, 220, "15b_np_swipe_down" },''')
t=t.replace('"15b_np_swipe_down"','"16_np_swipe_down"')
t=t.replace('"16_music_back_home"','"17_music_back_home"')
t=t.replace('"17_home_scroll"','"18_home_scroll"')
t=t.replace('"18_home_files"','"19_home_files"')
t=t.replace('"19_files_music"','"20_files_music"')
t=t.replace('"20_files_neon_harbor"','"21_files_neon_harbor"')
t=t.replace('"21_files_afterglow"','"22_files_afterglow"')
t=t.replace('"22_files_longpress"','"23_files_longpress"')
t=t.replace('"23_files_second_item"','"24_files_second_item"')
t=t.replace('"24_files_delete"','"25_files_delete"')
t=t.replace('"25_dialog_confirm"','"26_dialog_confirm"')
t=t.replace('"26_back_artist"','"27_back_artist"')
t=t.replace('"27_back_artists"','"28_back_artists"')
t=t.replace('"28_back_root"','"29_back_root"')
t=t.replace('"29_back_home"','"30_back_home"')
t=t.replace('"30_home_settings"','"31_home_settings"')
t=t.replace('"31_settings_shuffle"','"32_settings_shuffle"')
t=t.replace('"32_settings_sleep"','"33_settings_sleep"')
t=t.replace('"33_settings_scroll"','"34_settings_scroll"')
t=t.replace('"34_settings_accent"','"35_settings_accent"')
t=t.replace('"35_settings_equalizer"','"36_settings_equalizer"')
t=t.replace('"36_eq_jazz"','"37_eq_jazz"')
t=t.replace('"37_eq_band"','"38_eq_band"')
t=t.replace('"38_eq_back"','"39_eq_back"')
t=t.replace('"39_settled"','"40_settled"')
# library tour: play a row too
t=t.replace('''    { T_TAP,   200, 176, 200, 176,  70, "04_play_all" },
    { T_WAIT,    0,   0,   0,   0, 420, "05_now_playing" },
    { T_SWIPE, 240, 200, 240, 340, 220, "06_back_to_album" },''','''    { T_TAP,   160, 250, 160, 250,  70, "04_play_row" },
    { T_WAIT,    0,   0,   0,   0, 420, "05_now_playing" },
    { T_SWIPE, 240, 200, 240, 340, 220, "06_back_to_album" },
    { T_TAP,   200, 176, 200, 176,  70, "06b_play_all" },
    { T_WAIT,    0,   0,   0,   0, 420, "06c_now_playing" },
    { T_SWIPE, 240, 200, 240, 340, 220, "06d_back_to_album" },''')
open(p,'w',encoding='utf-8').write(t)
print('ok')

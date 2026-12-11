import re
p='tour.c'
t=open(p,encoding='utf-8').read()
start=t.index('static const tstep_t S[] = {')
end=t.index('};',start)+2
new='''static const tstep_t S[] = {
    { T_TAP,   120, 160, 120, 160,  70, "01_home_music" },
    { T_SWIPE, 240, 340, 240, 150, 200, "02_music_scroll" },
    { T_TAP,   200, 300, 200, 300,  70, "03_music_play_row" },
    { T_WAIT,    0,   0,   0,   0, 420, "04_now_playing" },
    { T_TAP,   240, 200, 240, 200,  70, "05_np_controls" },
    { T_SWIPE, 100, 438, 330, 438, 300, "06_np_seek" },
    { T_TAP,   384, 232, 384, 232,  70, "07_np_next" },
    { T_TAP,   420,  52, 420,  52,  70, "08_np_to_library" },
    { T_TAP,    36,  58,  36,  58,  70, "09_music_back_to_np" },
    { T_SWIPE, 240, 350, 240, 150, 220, "10_np_lyrics" },
    { T_SWIPE, 240, 150, 240, 350, 220, "11_lyrics_close" },
    { T_TAP,   410,  12, 410,  12,  70, "12_np_volume" },
    { T_SWIPE, 400, 300, 400, 120, 260, "13_volume_drag" },
    { T_TAP,   240, 430, 240, 430,  70, "14_volume_close" },
    { T_SWIPE, 240, 200, 240, 340, 220, "15_np_swipe_down" },
    { T_TAP,    36,  58,  36,  58,  70, "16_music_back_home" },
    { T_SWIPE, 240, 400, 240,  60, 260, "17_home_scroll" },
    { T_TAP,   120, 330, 120, 330,  70, "18_home_files" },
    { T_TAP,   100, 130, 100, 130,  70, "19_files_music" },
    { T_TAP,   100, 130, 100, 130,  70, "20_files_neon_harbor" },
    { T_TAP,   100, 130, 100, 130,  70, "21_files_afterglow" },
    { T_LONG,  100, 110, 100, 110, 620, "22_files_longpress" },
    { T_TAP,   100, 260, 100, 260,  70, "23_files_second_item" },
    { T_TAP,   380, 420, 380, 420,  70, "24_files_delete" },
    { T_TAP,   122, 404, 122, 404,  70, "25_dialog_confirm" },
    { T_TAP,    36,  58,  36,  58,  70, "26_back_artist" },
    { T_TAP,    36,  58,  36,  58,  70, "27_back_artists" },
    { T_TAP,    36,  58,  36,  58,  70, "28_back_root" },
    { T_TAP,    36,  58,  36,  58,  70, "29_back_home" },
    { T_TAP,   140, 410, 140, 410,  70, "30_home_settings" },
    { T_TAP,   200, 130, 200, 130,  70, "31_settings_shuffle" },
    { T_TAP,   200, 210, 200, 210,  70, "32_settings_sleep" },
    { T_SWIPE, 240, 330, 240, 150, 220, "33_settings_scroll" },
    { T_TAP,   120, 400, 120, 400,  70, "34_settings_accent" },
    { T_TAP,   150, 230, 150, 230,  70, "35_settings_equalizer" },
    { T_TAP,   260, 118, 260, 118,  70, "36_eq_jazz" },
    { T_SWIPE,  60, 300,  60, 200, 220, "37_eq_band" },
    { T_TAP,    30,  58,  30,  58,  70, "38_eq_back" },
};'''
t=t[:start]+new+t[end:]
t=t.replace('printf("[tour] %-22s view=%d %-12s depth=%d track=%d playing=%d sel=%d tab=%d\\n",\n           name, app_view_kind(), view_name(app_view_kind()), app_stack_depth(),\n           cur_trk()->id, (int)M.playing, fs_sel_count(), M.tab);',
 'printf("[tour] %-22s view=%d %-12s depth=%d track=%d playing=%d t=%d sel=%d tab=%d ui=%d vol=%d acc=%d\\n",\n           name, app_view_kind(), view_name(app_view_kind()), app_stack_depth(),\n           cur_trk()->id, (int)M.playing, M.t_ms / 1000, fs_sel_count(), M.tab,\n           app_ui_flags(), M.volume, M.accent);')
open(p,'w',encoding='utf-8').write(t)
print('patched', 'view=%d' in t)

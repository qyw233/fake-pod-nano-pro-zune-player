p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('{ T_SWIPE, 240, 330, 240, 150, 220, "33_settings_scroll" },','{ T_SWIPE, 240, 380, 240, 180, 220, "33_settings_scroll" },')
t=t.replace('printf("[tour] %-22s view=%d %-12s depth=%d track=%d playing=%d t=%d sel=%d tab=%d ui=%d vol=%d acc=%d\\n",\n           name, app_view_kind(), view_name(app_view_kind()), app_stack_depth(),\n           cur_trk()->id, (int)M.playing, M.t_ms / 1000, fs_sel_count(), M.tab,\n           app_ui_flags(), M.volume, M.accent);',
 'printf("[tour] %-22s view=%-10s d=%d trk=%d play=%d t=%3ds sel=%d ui=%d vol=%d acc=%d sh=%d sl=%d br=%d pre=%s scroll=%d\\n",\n           name, view_name(app_view_kind()), app_stack_depth(),\n           cur_trk()->id, (int)M.playing, M.t_ms / 1000, fs_sel_count(),\n           app_ui_flags(), M.volume, M.accent, (int)M.shuffle, M.sleep_min,\n           M.brightness, pl_preset_name(M.preset), app_scroll());')
open(p,'w',encoding='utf-8').write(t)
print('ok')

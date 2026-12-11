p='tour.c'
t=open(p,encoding='utf-8').read()
t=t.replace('"vol=%d acc=%d sh=%d sl=%d br=%d pre=%s scroll=%d\\n",','"vol=%d acc=%d sh=%d sl=%d br=%d pre=%s scroll=%d ram=%dKB\\n",')
t=t.replace('M.brightness, pl_preset_name(M.preset), app_view_scroll());','M.brightness, pl_preset_name(M.preset), app_view_scroll(), app_asset_bytes() / 1024u);')
open(p,'w',encoding='utf-8').write(t)
print('ok')

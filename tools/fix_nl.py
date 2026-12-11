for p,old,new in [
 ('app.h','app_ui_flags(void);         /* bit0 controls, bit1 lyrics, bit2 hud, bit3 dialog */\\nint         app_view_scroll(void);',
  'app_ui_flags(void);         /* bit0 controls, bit1 lyrics, bit2 hud, bit3 dialog */\nint         app_view_scroll(void);'),
 ('app.c','int app_view_scroll(void) { return top_view()->scroll; }\\nint app_ui_flags(void)',
  'int app_view_scroll(void) { return top_view()->scroll; }\nint app_ui_flags(void)')]:
    t=open(p,encoding='utf-8').read()
    t=t.replace(old,new)
    t=t.replace('\\n','\n') if False else t
    open(p,'w',encoding='utf-8').write(t)
print('done')

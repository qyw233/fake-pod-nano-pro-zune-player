import re,sys
css=open(r'G:\sgl界面\ref460\ref_app.css',encoding='utf-8').read()
print('len',len(css))
# split rules
rules=re.findall(r'([^{}]+)\{([^{}]*)\}',css)
want=['.mi','.r','.tt','.sub','.o','.m','.hd','.sb','.sc','.chip','.btn','.bt','.ck','.ab','.tg','.trk','.pf','.th','.sh','.sbr','.hb','.rg','.cv','.v','#hud','#dlg','#ts','#np','.ly','.ct','.a','.id','.pg','body','html','#s','#w','.pst','.tc','.tr','#lyl','.e']
for sel,body in rules:
    sel=sel.strip()
    if any(sel==w or sel.startswith(w+' ') or sel.startswith(w+'.') or sel.startswith(w+':') or sel.startswith(w+',') or (w in sel and ',' in sel and w in [x.strip() for x in sel.split(',')]) for w in want):
        print(sel,'{',body.strip(),'}')

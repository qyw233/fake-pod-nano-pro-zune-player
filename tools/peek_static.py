import re
js=open(r'G:\sgl界面\ref460\ref_static.js',encoding='utf-8').read()
print('total',len(js))
for pat in ['const V=','function act','function push','pointerdown','const S=','data:image','const AL=','const LY=','id="np"','V.home','V.music','V.settings','V.fi','V.eq','V.al','V.ar']:
    idx=[m.start() for m in re.finditer(re.escape(pat),js)]
    print(pat,len(idx),idx[:6])
# what's the biggest run of base64?
m=re.search(r'data:image/[a-z]+;base64,',js)
print('first image at',m.start() if m else None)
print(js[:1200])

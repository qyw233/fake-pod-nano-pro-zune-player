import re,glob,os
for n in ['p02','p03']:
    t=open(rf'G:\sgl界面\ref460\pages\dom\{n}.body.html',encoding='utf-8').read()
    # strip data-dc-tpl attrs and svg paths for readability
    t=re.sub(r' data-dc-tpl="\d+"','',t)
    t=re.sub(r'<svg[^>]*>.*?</svg>',lambda m:'[SVG]',t,flags=re.S)
    t=re.sub(r'></div>','>\n</div>',t)
    print('='*20,n,len(t)); print(t)

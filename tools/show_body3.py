import re
def clean(n):
    t=open(rf'G:\sgl界面\ref460\pages\dom\{n}.body.html',encoding='utf-8').read()
    t=re.sub(r' data-dc-tpl="\d+"','',t)
    t=re.sub(r'<svg[^>]*>.*?</svg>','[SVG]',t,flags=re.S)
    t=re.sub(r'<script.*?</script>','',t,flags=re.S)
    t=re.sub(r'<div id="dc-root">.*?<div class="s">','',t,flags=re.S)
    return t
for n in ['p11','p12','p13','p14','p15','p04','p05']:
    print('='*25,n); print(clean(n)[:3500]); print()

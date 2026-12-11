import re
def clean(n):
    t=open(rf'G:\sgl界面\ref460\pages\dom\{n}.body.html',encoding='utf-8').read()
    t=re.sub(r' data-dc-tpl="\d+"','',t)
    t=re.sub(r'<svg[^>]*>.*?</svg>','[SVG]',t,flags=re.S)
    t=re.sub(r'<script.*?</script>','',t,flags=re.S)
    t=re.sub(r'<div id="dc-root">.*?<div class="s">','',t,flags=re.S)
    return t
for n in ['p06','p07','p08','p09','p10']:
    print('='*25,n); print(clean(n)[:3000])

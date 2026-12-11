import re
p=r'G:\download\MP3 触摸版 460×460 · 静态参考.html'
t=open(p,encoding='utf-8').read()
print('len',len(t))
scripts=re.findall(r'<script[^>]*>(.*?)</script>',t,re.S)
print('scripts',len(scripts),[len(s) for s in scripts])
js='\n\n'.join(scripts)
open(r'G:\sgl界面\ref460\ref_static.js','w',encoding='utf-8').write(js)
m=re.search(r'<style>(.*?)</style>',t,re.S)
print('css',len(m.group(1)) if m else None)
if m: open(r'G:\sgl界面\ref460\ref_static.css','w',encoding='utf-8').write(m.group(1))
body=re.search(r'<body>(.*?)<script',t,re.S)
print('body',len(body.group(1)) if body else None)
if body: open(r'G:\sgl界面\ref460\ref_static_body.html','w',encoding='utf-8').write(body.group(1))

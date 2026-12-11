import re,os,io
p=r'G:\download\MP3 播放器 · 460×460 触摸交互版.html'
t=open(p,encoding='utf-8').read()
out=r'G:\sgl界面\ref460'
os.makedirs(out,exist_ok=True)
# split head/style/body/script
m=re.search(r'<style>(.*?)</style>',t,re.S)
open(os.path.join(out,'ref_app.css'),'w',encoding='utf-8').write(m.group(1))
scripts=re.findall(r'<script[^>]*>(.*?)</script>',t,re.S)
print('scripts',len(scripts),[len(s) for s in scripts])
js='\n\n'.join(scripts)
open(os.path.join(out,'ref_app.js'),'w',encoding='utf-8').write(js)
body=re.search(r'<body>(.*?)<script',t,re.S)
if body: open(os.path.join(out,'ref_body.html'),'w',encoding='utf-8').write(body.group(1))
print('css',len(m.group(1)),'js',len(js))

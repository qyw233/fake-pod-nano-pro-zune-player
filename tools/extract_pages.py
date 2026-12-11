import re,base64,gzip,os,hashlib
p=r'G:\download\MP3 触摸版 460×460 · 静态参考.html'
t=open(p,encoding='utf-8').read()
cands=re.findall(r'"([A-Za-z0-9+/=]{1000,})"',t)
out=r'G:\sgl界面\ref460\pages'
os.makedirs(out,exist_ok=True)
i=0
for c in cands:
    raw=base64.b64decode(c)
    data=gzip.decompress(raw) if raw[:2]==b'\x1f\x8b' else raw
    if not data.startswith(b'<!DOCTYPE html>'): continue
    txt=data.decode('utf-8')
    m=re.search(r'<title>(.*?)</title>',txt,re.S)
    ti=m.group(1).strip() if m else 'untitled'
    i+=1
    fn=os.path.join(out,f'p{i:02d}.html')
    open(fn,'wb').write(data)
    print(f'p{i:02d}', len(data), ti)

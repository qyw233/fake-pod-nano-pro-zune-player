import re,os,base64,hashlib
out=r'G:\sgl界面\ref460\img_src'
os.makedirs(out,exist_ok=True)
for tag,p in [('dyn',r'G:\download\MP3 播放器 · 460×460 触摸交互版.html'),('sta',r'G:\download\MP3 触摸版 460×460 · 静态参考.html')]:
    t=open(p,encoding='utf-8').read()
    # find data uris and also base64 chunks inside bundle (they may be raw b64 strings)
    uris=re.findall(r'data:(image/[a-z0-9+.-]+);base64,([A-Za-z0-9+/=]{100,})',t)
    print(tag,'data uris',len(uris))
    seen={}
    for i,(mt,b) in enumerate(uris):
        try: raw=base64.b64decode(b+'==')
        except Exception as e: print('  skip',e); continue
        h=hashlib.sha256(raw).hexdigest()[:10]
        ext={'image/jpeg':'jpg','image/png':'png','image/webp':'webp','image/svg+xml':'svg'}.get(mt,'bin')
        if h in seen: seen[h][1].append(i); continue
        fn=os.path.join(out,f'{tag}_{i:02d}_{h}.{ext}')
        open(fn,'wb').write(raw)
        seen[h]=[fn,[i]]
        print('  ',i,mt,len(raw),fn)
    print('  unique',len(seen))

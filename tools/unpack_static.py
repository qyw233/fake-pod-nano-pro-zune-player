import re,base64,gzip,io,os,hashlib
p=r'G:\download\MP3 触摸版 460×460 · 静态参考.html'
t=open(p,encoding='utf-8').read()
cands=re.findall(r'"([A-Za-z0-9+/=]{1000,})"',t)
print('cands',len(cands))
out=r'G:\sgl界面\ref460\sta_files'
os.makedirs(out,exist_ok=True)
seen=set()
for i,c in enumerate(cands):
    try: raw=base64.b64decode(c)
    except Exception as e: print(i,'b64 fail',e); continue
    data=raw
    if raw[:2]==b'\x1f\x8b':
        try: data=gzip.decompress(raw)
        except Exception as e: print(i,'gz fail',e); continue
    h=hashlib.sha256(data).hexdigest()[:10]
    kind='jpg' if data[:2]==b'\xff\xd8' else 'png' if data[:8]==b'\x89PNG\r\n\x1a\n' else 'woff2' if data[:4]==b'wOF2' else 'woff' if data[:4]==b'wOFF' else 'bin'
    print(i,len(raw),'->',len(data),kind,h)
    if h in seen: continue
    seen.add(h)
    fn=os.path.join(out,f'f{i:02d}_{h}.{kind}')
    open(fn,'wb').write(data)
print('unique',len(seen))

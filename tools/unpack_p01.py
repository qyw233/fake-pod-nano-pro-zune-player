import re,base64,gzip
t=open(r'G:\sgl界面\ref460\pages\p01.html',encoding='utf-8').read()
c=re.findall(r'"([A-Za-z0-9+/=]{500,})"',t)
print('cands',len(c),[len(x) for x in c][:10])
for i,x in enumerate(c[:5]):
    raw=base64.b64decode(x)
    print(i,'raw magic',raw[:4])
    data=gzip.decompress(raw) if raw[:2]==b'\x1f\x8b' else raw
    print('  ',len(data),data[:120])

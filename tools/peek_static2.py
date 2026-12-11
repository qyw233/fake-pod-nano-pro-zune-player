import re,json,base64,os
p=r'G:\download\MP3 触摸版 460×460 · 静态参考.html'
t=open(p,encoding='utf-8').read()
# bundler likely has a JSON manifest with base64 file contents; find long b64 strings
cands=re.findall(r'"([^"]{2000,})"',t)
print('long string candidates',len(cands))
for i,c in enumerate(cands[:8]):
    print(i,len(c),c[:60])
# also look for keys like {"/img/..." or files array
for pat in ['files','assets','__bundler','base64','.jpg','.png','.woff']:
    print(pat,t.count(pat))

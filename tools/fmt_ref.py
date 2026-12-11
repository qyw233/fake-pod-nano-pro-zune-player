import re
p=r'G:\sgl界面\ref460\ref_app.js'
t=open(p,encoding='utf-8').read()
out=[];i=0;n=len(t);q=None
while i<n:
    c=t[i]
    if q:
        out.append(c)
        if c=='\\': out.append(t[i+1]); i+=2; continue
        if c==q: q=None
        i+=1; continue
    if c in '"\'`': q=c; out.append(c); i+=1; continue
    out.append(c)
    if c==';': out.append('\n')
    elif c=='{': out.append('\n')
    elif c=='}': out.append('\n')
    i+=1
s=''.join(out)
lines=[l for l in s.split('\n')]
res=[]
for l in lines:
    while len(l)>150:
        res.append(l[:150]); l='   '+l[150:]
    res.append(l)
open(r'G:\sgl界面\ref460\ref_app_fmt.js','w',encoding='utf-8').write('\n'.join(res))
print(len(res))

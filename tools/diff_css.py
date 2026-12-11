import re,os,difflib
a=open(r'G:\sgl界面\ref460\ref_app.css',encoding='utf-8').read()
b=open(r'G:\sgl界面\ref460\pages\dom\p01.css',encoding='utf-8').read()
print(len(a),len(b))
def rules(css):
    out={}
    for sel,body in re.findall(r'([^{}]+)\{([^{}]*)\}',css):
        out[sel.strip()]=body.strip()
    return out
ra,rb=rules(a),rules(b)
print('rules dyn',len(ra),'sta',len(rb))
only_a=[k for k in ra if k not in rb]
only_b=[k for k in rb if k not in ra]
print('only dyn',len(only_a),only_a[:20])
print('only sta',len(only_b),only_b[:20])
diff=[(k,ra[k],rb[k]) for k in ra if k in rb and ra[k]!=rb[k]]
print('changed',len(diff))
for k,x,y in diff[:25]:
    print(' ',k,'\n   dyn:',x[:150],'\n   sta:',y[:150])

import re
css=open(r'G:\sgl界面\ref460\ref_app.css',encoding='utf-8').read()
css=re.sub(r'base64,[A-Za-z0-9+/=]+','base64,<IMG>',css)
rules=re.findall(r'([^{}]+)\{([^{}]*)\}',css)
out=[]
for sel,body in rules:
    sel=' '.join(sel.split())
    out.append(f'{sel} {{ {body.strip()} }}')
open(r'G:\sgl界面\ref460\design_rules.txt','w',encoding='utf-8').write('\n'.join(out))
print(len(out))
for l in out: print(l[:400])

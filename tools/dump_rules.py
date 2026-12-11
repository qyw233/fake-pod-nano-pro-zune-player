import re
css=open(r'G:\sgl界面\ref460\pages\dom\p01.css',encoding='utf-8').read()
# drop @font-face blocks
css2=re.sub(r'@font-face\s*\{[^}]*\}','',css)
rules=re.findall(r'([^{}]+)\{([^{}]*)\}',css2)
out=[]
for sel,body in rules:
    sel=' '.join(sel.split())
    if not sel or sel.startswith('/*'): continue
    out.append(f'{sel} {{ {body.strip()} }}')
open(r'G:\sgl界面\ref460\design_rules.txt','w',encoding='utf-8').write('\n'.join(out))
print(len(out))
print('\n'.join(out))

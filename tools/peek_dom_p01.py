import re
t=open(r'C:\Users\23664\AppData\Local\Temp\pg_p01.dom.html',encoding='utf-8',errors='replace').read()
print('len',len(t))
# find body content
m=re.search(r'<body[^>]*>(.*)</body>',t,re.S)
b=m.group(1)
print('body len',len(b))
print(b[:1500])
print('...')
# styles
sty=re.findall(r'<style[^>]*>(.*?)</style>',t,re.S)
print('styles',[len(x) for x in sty])
for x in sty:
    if '.mi' in x: print('MI RULE:',re.findall(r'[^{}]*\.mi[^{}]*\{[^}]*\}',x)[:3])

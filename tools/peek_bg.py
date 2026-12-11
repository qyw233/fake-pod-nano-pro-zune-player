import re

for k in ["t2b", "t2d"]:
    s = open(r"G:\sgl界面\ref460\dom2_%s.html" % k, encoding="utf-8", errors="replace").read()
    s = re.sub(r"data:image/[a-z]+;base64,[A-Za-z0-9+/=]+", "IMG", s)
    i = s.find('class="s"')
    print("====", k)
    print(s[i:i + 1500])
    print()

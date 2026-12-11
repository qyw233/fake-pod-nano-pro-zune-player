import sys, re
s = open(r'G:\sgl界面\ref460\dom_t1_stripped.html', encoding='utf-8').read()
i = s.find('class="s"')
print(s[max(0, i - 300): i + int(sys.argv[1]) if len(sys.argv) > 1 else 6000])

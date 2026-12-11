import numpy as np, subprocess, os
from PIL import Image, ImageDraw
B=r'G:\sgl界面\sgl-player\build'
P=r'G:\sgl界面\ref460\pages'
rows=[]
for i in range(1,16):
    a=Image.open(os.path.join(B,'r%02d.bmp'%i)).convert('RGB')
    b=Image.open(os.path.join(P,'p%02d.png'%i)).convert('RGB')
    aa=np.asarray(a).astype(np.int16); bb=np.asarray(b).astype(np.int16)
    d=np.abs(aa-bb).max(axis=2)
    pct=(d>24).mean()*100
    print('p%02d  changed %5.2f%%  mean %5.2f'%(i,pct,np.abs(aa-bb).mean()))
    rows.append((i,a,b,pct))
# sheet: ref | ours for each, 5 per row, thumb 230
S=230
sheet=Image.new('RGB',(S*10+10, S*3+3*20+10),(18,18,20))
dr=ImageDraw.Draw(sheet)
for k,(i,a,b,pct) in enumerate(rows):
    c=k%5; r=k//5
    x=5+c*(S*2+4); y=20+r*(S+20)
    sheet.paste(b.resize((S,S)),(x,y)); sheet.paste(a.resize((S,S)),(x+S+2,y))
    dr.text((x,y-14),'p%02d ref|ours %.1f%%'%(i,pct),fill=(255,190,90))
sheet.save(r'G:\sgl界面\ref460\cmp_sheet.png')
print(sheet.size)

import numpy as np, os
from PIL import Image, ImageFont
B=r'G:\sgl界面\sgl-player\build'; P=r'G:\sgl界面\ref460\pages'
def ink(path,x0,y0,x1,y1,thr=110):
    a=np.asarray(Image.open(path).convert('L')).astype(int)[y0:y1,x0:x1]
    m=a>thr
    if not m.any(): return None
    ys,xs=np.where(m); return (x0+xs.min(),y0+ys.min(),x0+xs.max(),y0+ys.max())
for name,i,box in [('p03 title',3,(20,300,450,348)),('p02 title',2,(20,318,450,372)),('p06 row1',6,(95,112,350,158))]:
    o=ink(os.path.join(B,'r%02d.bmp'%i),*box); r=ink(os.path.join(P,'p%02d.png'%i),*box)
    print(name,'ours',o,'ref',r,'w',(o[2]-o[0]) if o else None,(r[2]-r[0]) if r else None)
for size in (36,44):
    f=ImageFont.truetype(r'C:\Windows\Fonts\segoeuil.ttf',size)
    print('segoe',size,f.getlength('midnight drive'))

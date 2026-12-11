import numpy as np, sys, os
from PIL import Image
B=r'G:\sgl界面\sgl-player\build'; P=r'G:\sgl界面\ref460\pages'
def ink(im,x0,y0,x1,y1,thr=90):
    a=np.asarray(im.convert('L')).astype(int)[y0:y1,x0:x1]
    m=a>thr
    if not m.any(): return None
    ys,xs=np.where(m)
    return (x0+xs.min(), y0+ys.min(), x0+xs.max(), y0+ys.max())
regions=[('home row1',1,0,30,300,120),('np title',2,20,315,440,375),('np sub',2,20,376,300,405),
         ('music row1 title',6,95,110,340,155),('music tab',6,60,25,460,85),
         ('album hd',9,50,20,300,90),('settings shuffle',15,15,95,200,130),
         ('files row1',11,55,95,300,135),('eq chip',14,20,95,120,142)]
for name,i,x0,y0,x1,y1 in regions:
    a=Image.open(os.path.join(B,'r%02d.bmp'%i)); b=Image.open(os.path.join(P,'p%02d.png'%i))
    ia=ink(a,x0,y0,x1,y1); ib=ink(b,x0,y0,x1,y1)
    print('%-18s ours=%s ref=%s'%(name,ia,ib))
    if ia and ib:
        print('   dx=%+d dy=%+d  (ours - ref)'%(ia[0]-ib[0], ia[1]-ib[1]))

import numpy as np
from PIL import Image
im=np.asarray(Image.open(r'G:\sgl界面\shots\lib_01_home_music.png').convert('RGB')).astype(int)
# find orange pixels (accent FA6800)
m=(im[:,:,0]>200)&(im[:,:,1]>60)&(im[:,:,1]<140)&(im[:,:,2]<40)
ys,xs=np.where(m)
import collections
print('orange cols',collections.Counter(xs).most_common(6))
for x in [455,456,457,458,459]:
    col=np.where(m[:,x])[0]
    print('col',x,'count',len(col),'range',(col.min(),col.max()) if len(col) else None)

import numpy as np
from PIL import Image
im=np.asarray(Image.open(r'G:\sgl界面\shots\v_31_settings_shuffle.png').convert('RGB')).astype(int)
m=(im[:,:,0]>200)&(im[:,:,1]>60)&(im[:,:,1]<140)&(im[:,:,2]<40)
for x in [455,456,457]:
    col=np.where(m[:,x])[0]
    # contiguous ranges
    rng=[]
    if len(col):
        s=col[0]; p=col[0]
        for y in col[1:]:
            if y>p+1: rng.append((s,p)); s=y
            p=y
        rng.append((s,p))
    print('x',x,rng[:8])

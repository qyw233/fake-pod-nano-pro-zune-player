import numpy as np, os
from PIL import Image
A=r'G:\sgl界面\sgl-player\demo\assets'
def png(name,w,h):
    d=np.fromfile(os.path.join(A,name),dtype='<u2').reshape(h,w)
    r=((d>>11)&31)<<3; g=((d>>5)&63)<<2; b=(d&31)<<3
    return Image.merge('RGB',[Image.fromarray(x.astype('uint8')) for x in (r,g,b)])
sheet=Image.new('RGB',(460*3,460),(0,0,0))
for i,n in enumerate(['cv460_afterglow.bin','cv460_glassrain.bin','cv460_mist.bin']):
    sheet.paste(png(n,460,460),(460*i,0))
sheet.resize((690,230)).save(r'G:\sgl界面\ref460\cover_check.png')
h=Image.new('RGB',(230*4,230))
for i in range(4):
    h.paste(png('home_%d.bin'%i,230,230),(230*i,0))
h.save(r'G:\sgl界面\ref460\home_check.png')
print('ok')

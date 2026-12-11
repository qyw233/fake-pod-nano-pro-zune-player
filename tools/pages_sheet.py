from PIL import Image
import os
root=r'G:\sgl界面\ref460\pages'
names=[f'p{i:02d}' for i in range(1,16)]
S=300; PAD=8; LAB=22
cols,rows=5,3
W=cols*(S+PAD)+PAD; H=rows*(S+LAB+PAD)+PAD
sheet=Image.new('RGB',(W,H),(24,24,26))
from PIL import ImageDraw
d=ImageDraw.Draw(sheet)
for i,n in enumerate(names):
    im=Image.open(os.path.join(root,n+'.png')).convert('RGB').resize((S,S),Image.LANCZOS)
    c,r=i%cols,i//cols
    x=PAD+c*(S+PAD); y=PAD+r*(S+LAB+PAD)
    sheet.paste(im,(x,y+LAB))
    d.text((x+2,y+4),n,fill=(255,180,80))
sheet.save(r'G:\sgl界面\ref460\pages_sheet.png')
print(sheet.size)

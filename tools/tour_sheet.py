from PIL import Image, ImageDraw
import glob, os
def sheet(pat,out,cols=6,size=230):
    fs=sorted(glob.glob(pat))
    if not fs: print('none',pat); return
    rows=(len(fs)+cols-1)//cols
    W=cols*(size+4)+4; H=rows*(size+18)+4
    sh=Image.new('RGB',(W,H),(18,18,20)); d=ImageDraw.Draw(sh)
    for i,f in enumerate(fs):
        im=Image.open(f).convert('RGB').resize((size,size),Image.LANCZOS)
        c,r=i%cols,i//cols; x=4+c*(size+4); y=4+r*(size+18)
        sh.paste(im,(x,y+14))
        d.text((x,y),os.path.basename(f).replace('.bmp','')[:34],fill=(255,190,90))
    sh.save(out); print(out, sh.size, len(fs))
sheet(r'G:\sgl界面\shots\t_*.bmp', r'G:\sgl界面\shots\main_sheet.png')
sheet(r'G:\sgl界面\shots\lib_*.bmp', r'G:\sgl界面\shots\lib_sheet.png')

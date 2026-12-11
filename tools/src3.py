from PIL import Image
import glob,os
files=sorted(glob.glob(r'G:\sgl界面\ref460\img_src\dyn_*.jpg'))
sheet=Image.new('RGB',(460*3,460))
for i,f in enumerate(files):
    sheet.paste(Image.open(f).convert('RGB'),(460*i,0))
sheet.resize((690,230)).save(r'G:\sgl界面\ref460\src3.png')
print([os.path.basename(f) for f in files])

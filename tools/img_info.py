from PIL import Image
import glob
for f in sorted(glob.glob(r'G:\sgl界面\ref460\img_src\dyn_*.jpg')):
    im=Image.open(f); print(f, im.size, im.mode)

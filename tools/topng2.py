from PIL import Image
for n in ['lib_03_open_album','lib_09_open_artist','lib_10_artist_album','lib_06_back_to_album']:
    Image.open(rf'G:\sgl界面\shots\{n}.bmp').save(rf'G:\sgl界面\shots\{n}.png')
print('ok')

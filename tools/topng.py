from PIL import Image
for n in ['05_np_controls','10_np_lyrics','12_np_volume','04_now_playing']:
    Image.open(rf'G:\sgl界面\shots\t_{n}.bmp').save(rf'G:\sgl界面\shots\v_{n}.png')
print('ok')

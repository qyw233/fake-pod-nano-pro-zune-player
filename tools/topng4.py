from PIL import Image
for n in ['m8_35_settings_accent','m8_02_music_scroll']:
    Image.open(rf'G:\sgl界面\shots\{n}.bmp').save(rf'G:\sgl界面\shots\{n}.png')
print('ok')

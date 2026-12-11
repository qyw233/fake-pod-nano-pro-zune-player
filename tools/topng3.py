from PIL import Image
for n in ['31_settings_shuffle','33_settings_scroll','34_settings_accent']:
    Image.open(rf'G:\sgl界面\shots\t_{n}.bmp').save(rf'G:\sgl界面\shots\v_{n}.png')
print('ok')

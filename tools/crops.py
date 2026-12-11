from PIL import Image
for n,box in [('16_music_back_home',(0,30,460,240)),('21_files_afterglow',(0,80,460,330)),('25_dialog_confirm',(0,80,460,330)),('19_files_music',(0,80,460,400))]:
    im=Image.open(rf'G:\sgl界面\shots\t_{n}.bmp').convert('RGB')
    im.crop(box).resize(((box[2]-box[0]),(box[3]-box[1]))).save(rf'G:\sgl界面\shots\crop_{n}.png')
print('ok')

from PIL import Image, ImageDraw
import os
picks=[('m8_01_home_music','music library'),('m8_04_now_playing','now playing'),
       ('m8_05_np_controls','controls'),('m8_10_np_lyrics','lyrics'),
       ('m8_24_files_second_item','files · 2 selected'),('m8_25_files_delete','delete confirm'),
       ('m8_35_settings_accent','settings · accent'),('m8_37_eq_jazz','equalizer')]
S=300; C=4
rows=(len(picks)+C-1)//C
sh=Image.new('RGB',(C*(S+6)+6, rows*(S+22)+6),(20,20,22)); d=ImageDraw.Draw(sh)
for i,(n,lab) in enumerate(picks):
    im=Image.open(os.path.join(r'G:\sgl界面\shots',n+'.bmp')).convert('RGB').resize((S,S),Image.LANCZOS)
    c,r=i%C,i//C; x=6+c*(S+6); y=6+r*(S+22)
    sh.paste(im,(x,y+16)); d.text((x,y),lab,fill=(255,190,90))
sh.save(r'G:\sgl界面\shots\final_sheet.png'); print(sh.size)

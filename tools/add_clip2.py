p='ui.c'; t=open(p,encoding='utf-8').read()

# draw_text clip
t=t.replace('''    int y = baseline - (font->font_height - font->base_line);
    float pen = (float)x;
    int total = 0;''','''    sgl_area_t *ar = clip_area(area);
    int y, total = 0;
    float pen = (float)x;

    if (ar == NULL) return 1;
    area = ar;
    y = baseline - (font->font_height - font->base_line);''')

# icons that talk to sgl directly
for sig in ['void ui_icon_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,\n                  sgl_color_t color)',
            'void ui_icon_skip(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,\n                  bool backward, sgl_color_t color)',
            'void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,\n                     int h, sgl_color_t color)',
            'void ui_icon_chevron_right(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,\n                           int h, sgl_color_t color)',
            'void ui_icon_speaker(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,\n                     sgl_color_t color)',
            'void ui_icon_list_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,\n                       sgl_color_t color)']:
    i=t.index(sig); j=t.index('{',i+len(sig))
    t=t[:j+1]+'\n    sgl_area_t *ar = clip_area(area);\n\n    if (ar == NULL) return;\n    area = ar;'+t[j+1:]
open(p,'w',encoding='utf-8').write(t)
print(t.count('clip_area(area)'))

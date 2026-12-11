p='ui.h'
t=open(p,encoding='utf-8').read()
t=t.replace('void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,\n                     int h, sgl_color_t color);',
 'void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,\n                     int h, sgl_color_t color);\nvoid ui_icon_chevron_right(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,\n                           int h, sgl_color_t color);')
open(p,'w',encoding='utf-8').write(t)

p='ui.c'
t=open(p,encoding='utf-8').read()
t=t.replace('''void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                     int h, sgl_color_t color)
{
    int t = 3;

    sgl_draw_line_noaa(surf, area, (int16_t)OX(x + w), (int16_t)y,
                       (int16_t)OX(x), (int16_t)(y + h / 2), color, (uint8_t)t, 255);
    sgl_draw_line_noaa(surf, area, (int16_t)OX(x), (int16_t)(y + h / 2),
                       (int16_t)OX(x + w), (int16_t)(y + h), color, (uint8_t)t, 255);
}''','''void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                     int h, sgl_color_t color)
{
    sgl_draw_line_noaa(surf, area, (int16_t)OX(x + w), (int16_t)y,
                       (int16_t)OX(x), (int16_t)(y + h / 2), color, 3, 255);
    sgl_draw_line_noaa(surf, area, (int16_t)OX(x), (int16_t)(y + h / 2),
                       (int16_t)OX(x + w), (int16_t)(y + h), color, 3, 255);
}

void ui_icon_chevron_right(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                           int h, sgl_color_t color)
{
    sgl_draw_line_noaa(surf, area, (int16_t)OX(x), (int16_t)y,
                       (int16_t)OX(x + w), (int16_t)(y + h / 2), color, 3, 255);
    sgl_draw_line_noaa(surf, area, (int16_t)OX(x + w), (int16_t)(y + h / 2),
                       (int16_t)OX(x), (int16_t)(y + h), color, 3, 255);
}''')
open(p,'w',encoding='utf-8').write(t)

p='pages.c'
t=open(p,encoding='utf-8').read()
t=t.replace('ui_icon_chevron(s, a, 434, y + 30, 8, 16, C_GRAY);','ui_icon_chevron_right(s, a, 432, y + 28, 9, 18, C_GRAY);')
open(p,'w',encoding='utf-8').write(t)
print('ok')

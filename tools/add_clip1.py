import re
# ---- ui.h: clip API
p='ui.h'; t=open(p,encoding='utf-8').read()
t=t.replace("/* slide offset for page transitions */\nvoid ui_set_offset(int dx);",
"/* slide offset for page transitions */\nvoid ui_set_offset(int dx);\n\n/* clip everything to a rect (scroll viewports) */\nvoid ui_clip(int x, int y, int w, int h);\nvoid ui_clip_off(void);")
open(p,'w',encoding='utf-8').write(t)

# ---- ui.c: clip implementation + apply in every primitive
p='ui.c'; t=open(p,encoding='utf-8').read()
t=t.replace('''static int s_dx;

#define OX(x) ((x) + s_dx)

void ui_set_offset(int dx) { s_dx = dx; }''','''static int s_dx;
static bool s_clip_on;
static sgl_area_t s_clip, s_tmp;

#define OX(x) ((x) + s_dx)

void ui_set_offset(int dx) { s_dx = dx; }

void ui_clip(int x, int y, int w, int h)
{
    s_clip.x1 = (int16_t)x;
    s_clip.y1 = (int16_t)y;
    s_clip.x2 = (int16_t)(x + w - 1);
    s_clip.y2 = (int16_t)(y + h - 1);
    s_clip_on = true;
}

void ui_clip_off(void) { s_clip_on = false; }

/* intersect the painter's dirty area with the active clip rect */
static sgl_area_t *clip_area(sgl_area_t *a)
{
    if (!s_clip_on) return a;
    s_tmp.x1 = (int16_t)(a->x1 > s_clip.x1 ? a->x1 : s_clip.x1);
    s_tmp.y1 = (int16_t)(a->y1 > s_clip.y1 ? a->y1 : s_clip.y1);
    s_tmp.x2 = (int16_t)(a->x2 < s_clip.x2 ? a->x2 : s_clip.x2);
    s_tmp.y2 = (int16_t)(a->y2 < s_clip.y2 ? a->y2 : s_clip.y2);
    if (s_tmp.x1 > s_tmp.x2 || s_tmp.y1 > s_tmp.y2) return NULL;
    return &s_tmp;
}''')

# primitives: insert clip at the start and use 'ar'
for fn in ['void ui_fill(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,\n             sgl_color_t color)',
           'void ui_fill_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,\n                   sgl_color_t color, uint8_t alpha)',
           'void ui_blit(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,\n             const sgl_pixmap_t *pixmap)',
           'void ui_blit_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,\n                   const sgl_pixmap_t *pixmap, uint8_t alpha)']:
    idx=t.index(fn)
    body_start=idx+len(fn)
    seg=t[body_start:body_start+400]
    seg=seg.replace('{\n    sgl_area_t r;\n','{\n    sgl_area_t r, *ar = clip_area(area);\n\n    if (ar == NULL) return;\n',1)
    seg=seg.replace('sgl_draw_fill_rect(surf, area,','sgl_draw_fill_rect(surf, ar,')
    seg=seg.replace('sgl_draw_fill_rect_pixmap(surf, area,','sgl_draw_fill_rect_pixmap(surf, ar,')
    t=t[:body_start]+seg+t[body_start+400:]

# ring / circle
t=t.replace('''void ui_ring(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
             int width, sgl_color_t color)
{
    sgl_draw_fill_circle_border(surf, area,''','''void ui_ring(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
             int width, sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    sgl_draw_fill_circle_border(surf, ar,''')
t=t.replace('''void ui_circle(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
               sgl_color_t color)
{
    sgl_draw_fill_circle(surf, area,''','''void ui_circle(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
               sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    sgl_draw_fill_circle(surf, ar,''')
open(p,'w',encoding='utf-8').write(t)
print('ui patched')

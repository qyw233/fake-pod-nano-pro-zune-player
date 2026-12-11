#ifndef UI_RGB888_H
#define UI_RGB888_H

#include <sgl_draw.h>

/* The selected surface uses packed, display-order RGB in its existing buffer. */
void ui_rgb888_target(const sgl_surf_t *surf);
bool ui_rgb888_active(const sgl_surf_t *surf);
uint8_t *ui_rgb888_pixel(const sgl_surf_t *surf, int x, int y);
uint32_t ui_rgb888_color(sgl_color_t color);

void ui_rgb888_fill(sgl_surf_t *surf, sgl_area_t *area, sgl_area_t rect,
                    uint32_t color, uint8_t opacity);
void ui_rgb888_blit(sgl_surf_t *surf, sgl_area_t *area, sgl_area_t rect,
                    const sgl_pixmap_t *image, const uint8_t *low_bits, uint8_t opacity);
void ui_rgb888_565_span(uint8_t *dst, const sgl_color_t *src, size_t count, bool bus_order);
void ui_rgb888_glyph(sgl_surf_t *surf, sgl_area_t *area, int x, int baseline,
                     const sgl_font_t *font, uint32_t index, uint32_t color);
void ui_rgb888_coverage(sgl_surf_t *surf, int x, int y, const uint8_t *coverage, int count, uint32_t color);
bool ui_rgb888_text_begin(sgl_surf_t *surf, sgl_area_t clip);
void ui_rgb888_text_end(sgl_surf_t *surf, uint32_t color);
bool ui_rgb888_gradient(sgl_surf_t *surf, sgl_area_t *area, int x, int start, int end, int from, int to);
void ui_rgb888_circle(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int radius,
                      int border, sgl_color_t color);
void ui_rgb888_line(sgl_surf_t *surf, sgl_area_t *area, int x1, int y1, int x2, int y2,
                    uint8_t width, sgl_color_t color);

#endif

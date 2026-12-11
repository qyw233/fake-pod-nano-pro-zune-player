#ifndef SGL_PLAYER_UNICODE_FONT_H
#define SGL_PLAYER_UNICODE_FONT_H

#include <sgl_core.h>

typedef struct {
    uint32_t address;
    uint16_t advance;
} unicode_outline_t;

/* 字形缓存与光栅化实测，供 frame_probe 汇总。 */
typedef struct {
    uint32_t hits;       /* 字形位图缓存命中 */
    uint32_t misses;     /* 需要重新解码 + 光栅化 */
    uint32_t page_loads; /* 需要解压轮廓页 */
    uint32_t raster_us;  /* 解码 + 光栅化耗时合计 */
} unicode_font_perf_t;

unicode_outline_t unicode_outline(uint32_t codepoint);
int unicode_advance(unicode_outline_t glyph, int size);
void unicode_warm(unicode_outline_t glyph, int size);
bool unicode_ink_bounds(unicode_outline_t glyph, int size, sgl_area_t *bounds);
void unicode_draw(sgl_surf_t *surface, sgl_area_t *area, int x, int baseline,
                  int size, unicode_outline_t glyph, sgl_color_t color);

/* 取累计值并清零。 */
void unicode_font_perf_take(unicode_font_perf_t *out);

#endif

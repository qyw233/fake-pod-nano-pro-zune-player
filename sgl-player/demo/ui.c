/*
 * ui.c - text / shape helpers for the 460x460 player.
 */
#include "ui.h"

#include <math.h>
#include <string.h>

#include "model.h"
#include "ui_rgb888.h"
#include "unicode_font.h"
#ifdef SGL_PLAYER_LOCAL_BACKEND
#include "music_ui_fonts.h"
#if defined(ESP_PLATFORM)
#include "album_layout.h"
#include "display_accel.h"
#endif
#endif
#ifdef SGL_PLAYER_FLASH_ASSETS
#include "flash_assets.h"
#endif
#if defined(ESP_PLATFORM)
#include "panel.h"
#endif

static int s_dx;
static bool s_clip_on;
static sgl_area_t s_clip, s_tmp;

#define OX(x) ((x) + s_dx)

void ui_set_offset(int dx) { s_dx = dx; }
int ui_offset(void) { return s_dx; }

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
}

sgl_color_t ui_accent(void)
{
    int rgb = pl_accent_rgb(M.accent);

    return sgl_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

/* ---------------------------------------------------------------- fonts */
static const struct {
    int               size;
    const sgl_font_t *font;
} s_faces[] = {
    { 14, &font14 }, { 15, &font15 }, { 16, &font16 }, { 17, &font17 },
    { 18, &font18 }, { 20, &font20 }, { 22, &font22 }, { 24, &font24 },
    { 26, &font26 }, { 28, &font28 }, { 30, &font30 }, { 32, &font32 },
    { 36, &font36 }, { 44, &font44 }, { 46, &font46 }, { 48, &font48 },
    { 50, &font50 }, { 52, &font52 },
};

const sgl_font_t *ui_font(int size)
{
    for (unsigned i = 0; i < sizeof(s_faces) / sizeof(s_faces[0]); i++)
        if (s_faces[i].size == size) return s_faces[i].font;
    return &font24;
}

static int font_size(const sgl_font_t *font)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (font == &music_font14) return 14;
    if (font == &music_font16) return 16;
    if (font == &music_font22) return 22;
    if (font == &music_font28) return 28;
    if (font == &music_font32) return 32;
#endif
    for (unsigned i = 0; i < sizeof(s_faces) / sizeof(s_faces[0]); i++)
        if (s_faces[i].font == font) return s_faces[i].size;
    if (font == &font20b) return 20;
    if (font == &font22b) return 22;
    return font->font_height * 3 / 4;
}

static int utf8_next(const char *s, uint32_t *out)
{
    const unsigned char *p = (const unsigned char *)s;

    if (p[0] < 0x80) { *out = p[0]; return 1; }
    const int count = p[0] >= 0xc2 && p[0] <= 0xdf ? 2 :
                      p[0] >= 0xe0 && p[0] <= 0xef ? 3 :
                      p[0] >= 0xf0 && p[0] <= 0xf4 ? 4 : 0;
    if (count) {
        uint32_t value = p[0] & (0x7fU >> count);
        for (int i = 1; i < count; ++i) {
            if ((p[i] & 0xc0) != 0x80) { *out = UINT32_MAX; return 1; }
            value = (value << 6) | (p[i] & 0x3f);
        }
        if ((count == 2 || value >= (count == 3 ? 0x800u : 0x10000u)) &&
            !(value >= 0xd800 && value <= 0xdfff) && value <= 0x10ffff) {
            *out = value;
            return count;
        }
    }
    *out = UINT32_MAX;
    return 1;
}

/* --------------------------------------------------------------- shapes */
void ui_fill(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
             sgl_color_t color)
{
    ui_fill_alpha(surf, area, x, y, w, h, color, 255);
}

void ui_fill_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                   sgl_color_t color, uint8_t alpha)
{
    sgl_area_t r, *ar = clip_area(area);

    if (ar == NULL) return;

    if (w <= 0 || h <= 0 || alpha == 0) return;
    r = (sgl_area_t){ (int16_t)OX(x), (int16_t)y,
                      (int16_t)(OX(x) + w - 1), (int16_t)(y + h - 1) };
    if (ui_rgb888_active(surf)) ui_rgb888_fill(surf, ar, r, ui_rgb888_color(color), alpha);
    else sgl_draw_fill_rect(surf, ar, &r, 0, color, alpha);
}

void ui_fill_rgb(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                 uint32_t rgb, uint8_t alpha)
{
    if (!ui_rgb888_active(surf)) {
        ui_fill_alpha(surf, area, x, y, w, h, sgl_rgb888_to_color(rgb), alpha);
        return;
    }
    sgl_area_t *ar = clip_area(area);
    if (ar == NULL || w <= 0 || h <= 0) return;
    const sgl_area_t rect = {OX(x), y, OX(x) + w - 1, y + h - 1};
    ui_rgb888_fill(surf, ar, rect, rgb, alpha);
}

/* RGB565 keeps only 32 red/blue and 64 green levels, so a smooth vertical ramp
 * is quantised into steps every few rows. Over artwork the texture hides them;
 * over a flat background the steps read as bands. Offsetting the quantiser with
 * a 4x4 Bayer pattern replaces each step with a fine texture the eye averages
 * back to the intended tone. */
static const uint8_t s_bayer4[16] = {
     0,  8,  2, 10,
    12,  4, 14,  6,
     3, 11,  1,  9,
    15,  7, 13,  5,
};

void ui_fill_alpha_dither(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                          sgl_color_t color, uint8_t alpha)
{
    if (ui_rgb888_active(surf)) {
        ui_fill_alpha(surf, area, x, y, w, h, color, alpha);
        return;
    }
    sgl_area_t *ar = clip_area(area);
    int x0, y0, x1, y1, py;
    const int sr_a = (int)color.ch.red * alpha;
    const int sg_a = (int)color.ch.green * alpha;
    const int sb_a = (int)color.ch.blue * alpha;
    const int inv = 255 - alpha;
    const int left = surf->x1, top = surf->y1;
    const int right = left + surf->w - 1, bottom = top + surf->h - 1;

    if (ar == NULL || w <= 0 || h <= 0 || alpha == 0 || surf->buffer == NULL) return;

    x0 = OX(x);
    y0 = y;
    x1 = x0 + w - 1;
    y1 = y0 + h - 1;
    if (x0 < ar->x1) x0 = ar->x1;
    if (y0 < ar->y1) y0 = ar->y1;
    if (x1 > ar->x2) x1 = ar->x2;
    if (y1 > ar->y2) y1 = ar->y2;
    if (x0 < left) x0 = left;
    if (y0 < top) y0 = top;
    if (x1 > right) x1 = right;
    if (y1 > bottom) y1 = bottom;
    if (x0 > x1 || y0 > y1) return;

    for (py = y0; py <= y1; ++py) {
        sgl_color_t *p = surf->buffer + (py - top) * surf->w + (x0 - left);
        const uint8_t *brow = &s_bayer4[(py & 3) * 4];
        for (int px = x0; px <= x1; ++px, ++p) {
            const int d16 = (int)brow[px & 3] << 4;
            p->ch.red   = (uint16_t)((sr_a + (int)p->ch.red   * inv + d16) >> 8);
            p->ch.green = (uint16_t)((sg_a + (int)p->ch.green * inv + d16) >> 8);
            p->ch.blue  = (uint16_t)((sb_a + (int)p->ch.blue  * inv + d16) >> 8);
        }
    }
}

void ui_frame(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
              int width, sgl_color_t color)
{
    ui_fill(surf, area, x, y, w, width, color);
    ui_fill(surf, area, x, y + h - width, w, width, color);
    ui_fill(surf, area, x, y, width, h, color);
    ui_fill(surf, area, x + w - width, y, width, h, color);
}

void ui_ring(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
             int width, sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    if (ui_rgb888_active(surf)) {
        if (width > 0) ui_rgb888_circle(surf, ar, OX(cx), cy, radius, width, color);
        return;
    }
    sgl_draw_fill_circle_border(surf, ar, (int16_t)OX(cx), (int16_t)cy,
                                (int16_t)radius, color, (int16_t)width, 255);
}

void ui_circle(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
               sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    if (ui_rgb888_active(surf)) {
        ui_rgb888_circle(surf, ar, OX(cx), cy, radius, 0, color);
        return;
    }
    sgl_draw_fill_circle(surf, ar, (int16_t)OX(cx), (int16_t)cy, (int16_t)radius,
                         color, 255);
}

void ui_blit(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
             const sgl_pixmap_t *pixmap)
{
    ui_blit_alpha(surf, area, x, y, w, h, pixmap, 255);
}

static void paint_home_background_raw(sgl_surf_t *surf, sgl_area_t *area, int asset_id)
{
    const sgl_pixmap_t *image = asset_use(asset_id);
#ifdef SGL_PLAYER_FLASH_ASSETS
    if (ui_rgb888_active(surf) && image) {
        const sgl_area_t rect = {OX(0), 0, OX(SCR_W - 1), SCR_H - 1};
        ui_rgb888_blit(surf, area, rect, image, assets_home_rgb888_low_bits(asset_id), 255);
        return;
    }
#endif
    if (image) ui_blit(surf, area, 0, 0, SCR_W, SCR_H, image);
    else ui_fill(surf, area, 0, 0, SCR_W, SCR_H, sgl_rgb(0, 0, 0));
}

void ui_home_background(sgl_surf_t *surf, sgl_area_t *area, int asset_id)
{
#if defined(ESP_PLATFORM)
    if (ui_rgb888_active(surf)) {
        panel_home_backdrop(surf, area, asset_id, paint_home_background_raw);
        return;
    }
#endif
    paint_home_background_raw(surf, area, asset_id);
}

void ui_blit_dim(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                 const sgl_pixmap_t *pixmap)
{
    sgl_area_t *ar = clip_area(area);
    if (ar == NULL || pixmap == NULL || w <= 0 || h <= 0) return;

    if (ui_rgb888_active(surf)) {
        ui_blit(surf, area, x, y, w, h, pixmap);
        ui_fill_alpha(surf, area, x, y, w, h, sgl_rgb(0, 0, 0), 187);
        return;
    }

    if (pixmap->format != SGL_PIXMAP_FMT_RGB565 || pixmap->bitmap.array == NULL ||
        pixmap->width == 0 || pixmap->height == 0) {
        ui_blit(surf, area, x, y, w, h, pixmap);
        ui_fill_alpha(surf, area, x, y, w, h, sgl_rgb(0, 0, 0), 187);
        return;
    }

    const int left = surf->x1, top = surf->y1;
    const int right = left + surf->w - 1, bottom = top + surf->h - 1;
    const int rx = OX(x);
    int x0 = rx, y0 = y, x1 = rx + w - 1, y1 = y + h - 1;
    if (x0 < ar->x1) x0 = ar->x1;
    if (y0 < ar->y1) y0 = ar->y1;
    if (x1 > ar->x2) x1 = ar->x2;
    if (y1 > ar->y2) y1 = ar->y2;
    if (x0 < left) x0 = left;
    if (y0 < top) y0 = top;
    if (x1 > right) x1 = right;
    if (y1 > bottom) y1 = bottom;
    if (x0 > x1 || y0 > y1) return;

    const uint16_t *src = (const uint16_t *)pixmap->bitmap.array;
    const int pw = (int)pixmap->width;
    const int ph = (int)pixmap->height;
    const int span = x1 - x0 + 1;

    if (pw == w && ph == h) {
        for (int py = y0; py <= y1; ++py) {
            uint16_t *dst = (uint16_t *)(surf->buffer + (py - top) * surf->w + (x0 - left));
            const uint16_t *srow = src + (py - y) * pw + (x0 - rx);
            int i = 0;
            if ((((uintptr_t)dst | (uintptr_t)srow) & 3U) == 0U) {
                const uint32_t *s32 = (const uint32_t *)srow;
                uint32_t *d32 = (uint32_t *)dst;
                const int pairs = span / 2;
                for (int p = 0; p < pairs; ++p) {
                    d32[p] = (s32[p] >> 2) & 0x39E739E7U;
                }
                i = pairs * 2;
            }
            for (; i < span; ++i) {
                dst[i] = (uint16_t)((srow[i] >> 2) & 0x39E7U);
            }
        }
    } else {
        for (int py = y0; py <= y1; ++py) {
            const int sy = (py - y) * ph / h;
            const uint16_t *srow = src + sy * pw;
            uint16_t *dst = (uint16_t *)(surf->buffer + (py - top) * surf->w + (x0 - left));
            for (int px = x0; px <= x1; ++px) {
                const int sx = (px - rx) * pw / w;
                *dst++ = (uint16_t)((srow[sx] >> 2) & 0x39E7U);
            }
        }
    }
}

void ui_blit_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                   const sgl_pixmap_t *pixmap, uint8_t alpha)
{
    sgl_area_t r, *ar = clip_area(area);

    if (ar == NULL) return;

    if (pixmap == NULL || w <= 0 || h <= 0) return;
    r = (sgl_area_t){ (int16_t)OX(x), (int16_t)y,
                      (int16_t)(OX(x) + w - 1), (int16_t)(y + h - 1) };
    if (ui_rgb888_active(surf) || pixmap->format == SGL_PIXMAP_FMT_RGB888)
        ui_rgb888_blit(surf, ar, r, pixmap, NULL, alpha);
    else {
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
        if (w == ALBUM_GRID_SIDE && h == ALBUM_GRID_SIDE && alpha == 255 &&
            pixmap->format == SGL_PIXMAP_FMT_RGB565 && pixmap->width == pixmap->height &&
            display_ppa_album_preview(surf, ar, &r, pixmap->bitmap.array, pixmap->width)) return;
#endif
        sgl_draw_fill_rect_pixmap(surf, ar, &r, 0, pixmap, alpha);
    }
}

/* ----------------------------------------------------------------- text */
int ui_baseline(int y_top, int line_h, const sgl_font_t *font)
{
    int asc = font->font_height - font->base_line;

    if (line_h <= 0) return y_top + asc;
    return y_top + (line_h - font->font_height) / 2 + asc;
}

static int draw_text(sgl_surf_t *surf, sgl_area_t *area, int x, int baseline,
                     const sgl_font_t *font, sgl_color_t color, const char *str,
                     float tracking, int max_w)
{
    sgl_area_t *ar = clip_area(area);
    int y, total = 0;
    float pen = (float)x;
    const int size = font_size(font);

    if (ar == NULL) return 1;
    area = ar;
    y = baseline - (font->font_height - font->base_line);
    if (baseline + font->base_line + 4 < ar->y1 || y - 4 > ar->y2) return 1;
    const bool rgb888 = ui_rgb888_active(surf);
    const uint32_t rgb = rgb888 ? ui_rgb888_color(color) : 0;

    while (*str) {
        uint32_t uni;
        int n = utf8_next(str, &uni);
        const uint32_t idx = sgl_search_unicode_ch_index(font, uni);
        const unicode_outline_t outline = idx ? (unicode_outline_t){0} : unicode_outline(uni);
        const int adv = idx ? (int)((font->table[idx].adv_w + 8) >> 4) : unicode_advance(outline, size);

        if (max_w > 0 && total + adv > max_w) {
            /* "..." tail */
            for (int d = 0; d < 3; d++)
                ui_fill(surf, area, (int)(pen + d * 4), baseline - 3, 2, 2, color);
            return 0;
        }
        if (pen + adv + size >= ar->x1 && pen - size <= ar->x2) {
            if (idx && rgb888) {
                ui_rgb888_glyph(surf, area, (int)lroundf(pen), baseline, font, idx, rgb);
            } else if (idx) {
                sgl_draw_character(surf, area, (int16_t)lroundf(pen), (int16_t)y,
                                   idx, color, 255, font);
            } else {
                unicode_draw(surf, area, (int)lroundf(pen), baseline, size, outline, color);
            }
        }
        pen += (float)adv + tracking;
        total += adv + (int)tracking;
        str += n;
    }
    return 1;
}

bool ui_text_ink(const sgl_font_t *font, const char *str, int width, bool ellipsis, sgl_area_t *ink)
{
    *ink = (sgl_area_t){0, 0, -1, -1};
    const int size = font_size(font);
    int pen = 0;
    while (*str) {
        uint32_t uni;
        str += utf8_next(str, &uni);
        const uint32_t idx = sgl_search_unicode_ch_index(font, uni);
        const sgl_font_table_t *glyph = idx ? &font->table[idx] : NULL;
        const unicode_outline_t outline = idx ? (unicode_outline_t){0} : unicode_outline(uni);
        const int advance = glyph ? (int)((glyph->adv_w + 8) >> 4) : unicode_advance(outline, size);
        const bool truncated = ellipsis && pen + advance > width;
        sgl_area_t box;
        if (truncated) {
            box = (sgl_area_t){0, -3, 9, -2};
        } else if (glyph) {
            const int top = -glyph->ofs_y - glyph->box_h;
            box = (sgl_area_t){glyph->ofs_x, top, glyph->ofs_x + glyph->box_w - 1,
                               top + glyph->box_h - 1};
        } else {
            if (!unicode_ink_bounds(outline, size, &box)) return false;
        }
        if (box.x1 <= box.x2 && box.y1 <= box.y2) {
            box.x1 += pen;
            box.x2 += pen;
            if (ink->x2 < ink->x1) *ink = box;
            else sgl_area_selfmerge(ink, &box);
        }
        if (truncated) break;
        pen += advance;
        /* Bounded initial work for a long marquee. The caller can use its viewport. */
        if (!ellipsis && pen > width * 4) return false;
    }
    return true;
}

void ui_text(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
             const sgl_font_t *font, sgl_color_t color, const char *str,
             float tracking)
{
    draw_text(surf, area, OX(x), ui_baseline(y_top, line_h, font), font, color,
              str, tracking, 0);
}

void ui_text_baseline(sgl_surf_t *surf, sgl_area_t *area, int x, int baseline,
                      const sgl_font_t *font, sgl_color_t color, const char *str,
                      float tracking)
{
    draw_text(surf, area, OX(x), baseline, font, color, str, tracking, 0);
}

void ui_text_clip(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
                  const sgl_font_t *font, sgl_color_t color, const char *str,
                  float tracking, int max_w)
{
    draw_text(surf, area, OX(x), ui_baseline(y_top, line_h, font), font, color,
              str, tracking, max_w);
}

void ui_text_scroll(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
                    const sgl_font_t *font, sgl_color_t color, const char *str,
                    float tracking, int max_w, int scroll_x)
{
    if (str == NULL || max_w <= 0) return;

    const bool prev_on = s_clip_on;
    const sgl_area_t prev_clip = s_clip;
    const int rx = OX(x);
    int16_t x1 = (int16_t)rx;
    int16_t y1 = (int16_t)y_top;
    int16_t x2 = (int16_t)(rx + max_w - 1);
    int16_t y2 = (int16_t)(y_top + line_h - 1);

    if (prev_on) {
        if (prev_clip.x1 > x1) x1 = prev_clip.x1;
        if (prev_clip.y1 > y1) y1 = prev_clip.y1;
        if (prev_clip.x2 < x2) x2 = prev_clip.x2;
        if (prev_clip.y2 < y2) y2 = prev_clip.y2;
    }
    if (x1 <= x2 && y1 <= y2) {
        s_clip = (sgl_area_t){ x1, y1, x2, y2 };
        s_clip_on = true;
        draw_text(surf, area, rx - (scroll_x > 0 ? scroll_x : 0),
                  ui_baseline(y_top, line_h, font), font, color, str, tracking, 0);
    }
    s_clip = prev_clip;
    s_clip_on = prev_on;
}

int ui_text_width(const sgl_font_t *font, const char *str, float tracking)
{
    float w = 0.0f;
    const int size = font_size(font);

    while (*str) {
        uint32_t uni;
        int n = utf8_next(str, &uni);
        const uint32_t idx = sgl_search_unicode_ch_index(font, uni);
        const int advance = idx ? (int)((font->table[idx].adv_w + 8) >> 4)
                                : unicode_advance(unicode_outline(uni), size);
        w += advance + tracking;
        str += n;
    }
    return w < 0.0f ? 0 : (int)lroundf(w);
}

int ui_text_warm_step(const sgl_font_t *font, const char *str, int byte_offset, int budget)
{
    if (font == NULL || str == NULL || byte_offset < 0 || budget <= 0) return -1;
    const int size = font_size(font);
    const char *p = str + byte_offset;
    int warmed = 0;

    while (*p) {
        uint32_t uni;
        const int n = utf8_next(p, &uni);
        p += n;
        if (sgl_search_unicode_ch_index(font, uni) == 0) {
            unicode_warm(unicode_outline(uni), size);
            if (++warmed >= budget) {
                return *p ? (int)(p - str) : -1;
            }
        }
    }
    return -1;
}

void ui_text_right(sgl_surf_t *surf, sgl_area_t *area, int right, int y_top,
                   int line_h, const sgl_font_t *font, sgl_color_t color,
                   const char *str, float tracking)
{
    ui_text(surf, area, right - ui_text_width(font, str, tracking), y_top, line_h,
            font, color, str, tracking);
}

void ui_text_center(sgl_surf_t *surf, sgl_area_t *area, int cx, int y_top,
                    int line_h, const sgl_font_t *font, sgl_color_t color,
                    const char *str, float tracking)
{
    ui_text(surf, area, cx - ui_text_width(font, str, tracking) / 2, y_top, line_h,
            font, color, str, tracking);
}

/* ---------------------------------------------------------------- icons */
static void icon_hline(sgl_surf_t *surf, sgl_area_t *area, int y, int x1, int x2, sgl_color_t color)
{
    if (ui_rgb888_active(surf)) {
        const sgl_area_t line = {sgl_min(x1, x2), y, sgl_max(x1, x2), y};
        ui_rgb888_fill(surf, area, line, ui_rgb888_color(color), 255);
    } else {
        sgl_draw_fill_hline(surf, area, y, x1, x2, 1, color, 255);
    }
}

static void icon_line(sgl_surf_t *surf, sgl_area_t *area, int x1, int y1, int x2, int y2,
                      sgl_color_t color, uint8_t width)
{
    if (ui_rgb888_active(surf)) ui_rgb888_line(surf, area, x1, y1, x2, y2, width, color);
    else sgl_draw_line_noaa(surf, area, x1, y1, x2, y2, color, width, 255);
}

void ui_segment(sgl_surf_t *surf, sgl_area_t *area, int x1, int y1, int x2, int y2,
                uint8_t width, sgl_color_t color)
{
    sgl_area_t *clipped = clip_area(area);
    if (clipped) icon_line(surf, clipped, OX(x1), y1, OX(x2), y2, color, width);
}

void ui_icon_pause(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                   sgl_color_t color)
{
    int bar = (size * 5 + 12) / 24;
    int gap = (size * 4 + 12) / 24;
    int h = (size * 18 + 12) / 24;
    int top = y + (size - h) / 2;
    int total = bar * 2 + gap;
    int left = x + (size - total) / 2;

    ui_fill(surf, area, left, top, bar, h, color);
    ui_fill(surf, area, left + bar + gap, top, bar, h, color);
}

void ui_icon_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                  sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    int h = (size * 18 + 12) / 24;
    int w = (h * 15 + 9) / 18;
    int top = y + (size - h) / 2;
    int left = x + (size - w) / 2;

    for (int i = 0; i < h; i++) {
        int d = (i < h / 2) ? (i + 1) : (h - i);
        int len = (d * w + (h / 2)) / (h / 2);

        if (len < 1) len = 1;
        icon_hline(surf, area, top + i, OX(left), OX(left) + len - 1, color);
    }
}

void ui_icon_skip(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                  bool backward, sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    int h = size;
    int w = size * 12 / 24;
    int bar = size * 3 / 24;
    int top = cy - h / 2;
    int gap = sgl_max(2, size / 12);
    int left = cx - (w + bar + gap) / 2;
    int triangle = backward ? left + bar + gap : left;

    for (int i = 0; i < h; i++) {
        int d = (i < h / 2) ? (i + 1) : (h - i);
        int len = (d * w + (h / 2)) / (h / 2);

        if (len < 1) len = 1;
        if (backward)
            icon_hline(surf, area, top + i, OX(triangle + w - len), OX(triangle + w - 1), color);
        else
            icon_hline(surf, area, top + i, OX(left), OX(left) + len - 1, color);
    }
    int bx = backward ? left : left + w + gap;
    ui_fill(surf, area, bx, top, bar, h, color);
}

void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                     int h, sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    icon_line(surf, area, OX(x + w), y, OX(x), y + h / 2, color, 3);
    icon_line(surf, area, OX(x), y + h / 2, OX(x + w), y + h, color, 3);
}

static void icon_lines(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size,
                       const uint8_t (*segments)[4], unsigned count, sgl_color_t color)
{
    sgl_area_t *clip = clip_area(a);
    if (!clip || y + size < clip->y1 || y > clip->y2) return;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *p = segments[i];
        icon_line(s, clip, OX(x + p[0] * size / 24), y + p[1] * size / 24,
                  OX(x + p[2] * size / 24), y + p[3] * size / 24,
                  color, sgl_max(2, size / 12));
    }
}

void ui_icon_bluetooth(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, bool crossed, sgl_color_t color)
{
    static const uint8_t mark[][4] = {
        {6,6,18,18}, {18,18,12,23}, {12,23,12,1}, {12,1,18,6}, {18,6,6,18},
    };
    static const uint8_t slash[][4] = {{2,2,22,22}};
    icon_lines(s, a, x, y, size, mark, SGL_ARRAY_SIZE(mark), color);
    if (crossed) icon_lines(s, a, x, y, size, slash, 1, color);
}

void ui_icon_repeat(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, bool one, sgl_color_t color)
{
    static const uint8_t arrows[][4] = {
        {4,10,4,7}, {4,7,19,7}, {16,3,20,7}, {20,7,16,11},
        {20,14,20,17}, {20,17,5,17}, {8,13,4,17}, {4,17,8,21},
    };
    static const uint8_t number[][4] = {{11,10,13,9}, {13,9,13,15}};
    icon_lines(s, a, x, y, size, arrows, SGL_ARRAY_SIZE(arrows), color);
    if (one) icon_lines(s, a, x, y, size, number, SGL_ARRAY_SIZE(number), color);
}

void ui_icon_shuffle(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, sgl_color_t color)
{
    static const uint8_t arrows[][4] = {
        {3,7,7,7}, {7,7,17,17}, {17,17,21,17}, {18,14,21,17}, {21,17,18,20},
        {3,17,7,17}, {7,17,10,14}, {14,10,17,7}, {17,7,21,7}, {18,4,21,7}, {21,7,18,10},
    };
    icon_lines(s, a, x, y, size, arrows, SGL_ARRAY_SIZE(arrows), color);
}

void ui_icon_chevron_right(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                           int h, sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    icon_line(surf, area, OX(x), y, OX(x + w), y + h / 2, color, 3);
    icon_line(surf, area, OX(x + w), y + h / 2, OX(x), y + h, color, 3);
}

void ui_icon_note(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                  sgl_color_t color)
{
    int r = size / 6;

    ui_circle(surf, area, x + r, y + size - r - 2, r, color);
    ui_circle(surf, area, x + size - r - 2, y + size - r - 4, r, color);
    ui_fill(surf, area, x + r * 2 - 2, y + 2, 3, size - r - 3, color);
    ui_fill(surf, area, x + size - 4, y, 3, size - r - 3, color);
    ui_fill(surf, area, x + r * 2 - 2, y + 2, size - r * 2 - 1, 4, color);
}

void ui_icon_folder(sgl_surf_t *surf, sgl_area_t *area, int x, int y,
                    sgl_color_t color)
{
    ui_fill(surf, area, x, y + 3, 9, 3, color);
    ui_fill(surf, area, x, y + 5, 26, 16, color);
}

void ui_icon_file(sgl_surf_t *surf, sgl_area_t *area, int x, int y,
                  sgl_color_t color)
{
    ui_fill(surf, area, x + 3, y + 1, 14, 20, color);
    ui_fill(surf, area, x + 17, y + 1, 6, 6, color);
}

void ui_icon_speaker(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                     sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    int h = size * 9 / 15;
    int w = size / 3;
    int top = y + (size - h) / 2;

    for (int i = 0; i < h; i++) {
        int d = (i < h / 2) ? (i + 1) : (h - i);
        int len = (d * w + (h / 2)) / (h / 2);

        const int left = OX(x + size / 2 - w / 2);
        icon_hline(surf, area, top + i, left, left + len - 1, color);
    }
    ui_fill(surf, area, x + size / 2, y + size / 4, 2, size / 2, color);
}

void ui_icon_list_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                       sgl_color_t color)
{
    sgl_area_t *ar = clip_area(area);

    if (ar == NULL) return;
    area = ar;
    int t = 2;

    ui_fill(surf, area, x, y + 4, size * 12 / 24, t, color);
    ui_fill(surf, area, x, y + 11, size * 12 / 24, t, color);
    ui_fill(surf, area, x, y + 18, size * 7 / 24, t, color);

    int px = x + size * 18 / 24, py = y + size * 14 / 24;
    int h = size * 8 / 24, w = size * 6 / 24;

    for (int i = 0; i < h; i++) {
        int d = (i < h / 2) ? (i + 1) : (h - i);
        int len = (d * w + (h / 2)) / (h / 2);

        icon_hline(surf, area, py + i, OX(px), OX(px) + len - 1, color);
    }
}

void ui_icon_cross(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                   sgl_color_t color)
{
    for (int i = 0; i < size; i++) {
        ui_fill(surf, area, cx - size / 2 + i, cy - size / 2 + i, 2, 2, color);
        ui_fill(surf, area, cx + size / 2 - i, cy - size / 2 + i, 2, 2, color);
    }
}

void ui_icon_plus(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                  sgl_color_t color)
{
    ui_fill(surf, area, cx - size / 2, cy - 1, size, 2, color);
    ui_fill(surf, area, cx - 1, cy - size / 2, 2, size, color);
}

void ui_bars(sgl_surf_t *surf, sgl_area_t *area, int x, int bottom, uint32_t ms,
             bool playing, sgl_color_t color)
{
    static const int ph[4] = { 0, 3, 6, 2 };
    int heights[4] = { 18, 18, 18, 18 };

    if (playing) {
        for (int i = 0; i < 4; i++) {
            int t = (int)(ms / 6 + ph[i] * 37) % 360;
            heights[i] = 8 + (int)(10.0f * (0.5f + 0.5f * sinf((float)t * 3.14159f / 180.0f)));
        }
    }
    for (int i = 0; i < 4; i++)
        ui_fill(surf, area, x + i * 8, bottom - heights[i], 5, heights[i], color);
}

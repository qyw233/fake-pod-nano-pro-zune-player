#include "ui_rgb888.h"

#include <string.h>

#include "ui.h"
#if defined(ESP_PLATFORM) && defined(SGL_PLAYER_LOCAL_BACKEND)
#include "display_accel.h"
#endif

static const sgl_surf_t *target;

void ui_rgb888_target(const sgl_surf_t *surf) { target = surf; }
bool ui_rgb888_active(const sgl_surf_t *surf) { return target != NULL && surf == target; }

uint8_t *ui_rgb888_pixel(const sgl_surf_t *surf, int x, int y)
{
    return (uint8_t *)surf->buffer + ((size_t)(y - surf->y1) * surf->w + x - surf->x1) * 3;
}

static inline uint32_t expand565(uint16_t pixel)
{
    const unsigned r = (pixel >> 8) & 248;
    const unsigned g = (pixel >> 3) & 252;
    const unsigned b = (pixel << 3) & 248;
    return ((r | (r >> 5)) << 16) | ((g | (g >> 6)) << 8) | (b | (b >> 5));
}

uint32_t ui_rgb888_color(sgl_color_t color)
{
#if CONFIG_SGL_FBDEV_PIXEL_DEPTH == SGL_COLOR_RGB565
    return expand565(color.full);
#else
    return sgl_color_value(color);
#endif
}

static inline void store_rgb(uint8_t *dst, uint32_t rgb)
{
    dst[0] = rgb >> 16;
    dst[1] = rgb >> 8;
    dst[2] = rgb;
}

/* Exact round-to-nearest division by 255 for an 8-bit blend. */
static inline unsigned blend_channel(unsigned old, unsigned premul, unsigned inv)
{
    const unsigned sum = old * inv + premul + 128;
    return (sum + (sum >> 8)) >> 8;
}

static struct {
    uint8_t *mask;
    sgl_area_t rect;
    unsigned width;
    bool used;
} text_alpha;

static inline uint8_t *text_alpha_row(int x, int y)
{
    return text_alpha.mask + (size_t)(y - text_alpha.rect.y1) * text_alpha.width + x - text_alpha.rect.x1;
}

static inline void blend(uint8_t *dst, uint32_t rgb, unsigned alpha)
{
    if (alpha == 0) return;
    if (alpha == 255) {
        store_rgb(dst, rgb);
        return;
    }
    const unsigned inv = 255 - alpha;
    dst[0] = blend_channel(dst[0], (rgb >> 16) * alpha, inv);
    dst[1] = blend_channel(dst[1], ((rgb >> 8) & 255) * alpha, inv);
    dst[2] = blend_channel(dst[2], (rgb & 255) * alpha, inv);
}

static bool clip_to(sgl_surf_t *surf, sgl_area_t *area, sgl_area_t *rect)
{
    return rect->x1 <= rect->x2 && rect->y1 <= rect->y2 &&
           sgl_area_selfclip(rect, area) && sgl_surf_clip(surf, rect, rect);
}

void ui_rgb888_fill(sgl_surf_t *surf, sgl_area_t *area, sgl_area_t rect,
                    uint32_t color, uint8_t opacity)
{
    if (!opacity || !clip_to(surf, area, &rect)) return;
    if (text_alpha.mask) {
        text_alpha.used = true;
        for (int y = rect.y1; y <= rect.y2; ++y) {
            uint8_t *dst = text_alpha_row(rect.x1, y);
            for (int x = rect.x1; x <= rect.x2; ++x, ++dst)
                *dst = blend_channel(*dst, opacity * 255U, 255 - opacity);
        }
        return;
    }
#if defined(ESP_PLATFORM) && defined(SGL_PLAYER_LOCAL_BACKEND)
    if (opacity < 255 && rect.y2 > rect.y1 && display_option(DISPLAY_PPA_SCRIMS)) {
        uint8_t *mask = display_ppa_mask(surf, &rect);
        if (mask) {
            memset(mask, opacity, (size_t)(rect.x2 - rect.x1 + 1) * (rect.y2 - rect.y1 + 1));
            if (display_ppa_blend(surf, &rect, color, DISPLAY_PPA_SCRIMS)) return;
        }
    }
#endif
    const unsigned inv = 255 - opacity;
    const unsigned r = (color >> 16) * opacity;
    const unsigned g = ((color >> 8) & 255) * opacity;
    const unsigned b = (color & 255) * opacity;
    for (int y = rect.y1; y <= rect.y2; ++y) {
        uint8_t *dst = ui_rgb888_pixel(surf, rect.x1, y);
        if (opacity == 255) {
            for (int x = rect.x1; x <= rect.x2; ++x, dst += 3) store_rgb(dst, color);
        } else {
            for (int x = rect.x1; x <= rect.x2; ++x, dst += 3) {
                dst[0] = blend_channel(dst[0], r, inv);
                dst[1] = blend_channel(dst[1], g, inv);
                dst[2] = blend_channel(dst[2], b, inv);
            }
        }
    }
}

bool ui_rgb888_gradient(sgl_surf_t *surf, sgl_area_t *area, int x, int start, int end, int from, int to)
{
#if defined(ESP_PLATFORM) && defined(SGL_PLAYER_LOCAL_BACKEND)
    if (ui_rgb888_active(surf) && display_option(DISPLAY_PPA_SCRIMS)) {
        sgl_area_t rect = {x, start, x + SCR_W - 1, end - 1};
        if (!clip_to(surf, area, &rect)) return true;
        uint8_t *mask = display_ppa_mask(surf, &rect);
        if (!mask) return false;
        const size_t width = rect.x2 - rect.x1 + 1;
        const int span = end - start;
        for (int y = rect.y1; y <= rect.y2; ++y, mask += width) {
            const int step = y - start;
            memset(mask, (from * (span - step) + to * step + span / 2) / span, width);
        }
        return display_ppa_blend(surf, &rect, 0, DISPLAY_PPA_SCRIMS);
    }
#else
    (void)surf; (void)area; (void)x; (void)start; (void)end; (void)from; (void)to;
#endif
    return false;
}

void ui_rgb888_565_span(uint8_t *dst, const sgl_color_t *src, size_t count, bool bus_order)
{
    for (size_t i = 0; i < count; ++i, dst += 3) {
        const uint16_t pixel = src[i].full;
        store_rgb(dst, expand565(bus_order ? __builtin_bswap16(pixel) : pixel));
    }
}

void ui_rgb888_blit(sgl_surf_t *surf, sgl_area_t *area, sgl_area_t rect,
                    const sgl_pixmap_t *image, const uint8_t *low_bits, uint8_t opacity)
{
    sgl_area_t clip = rect;
    if (!image || !image->width || !image->height || !image->bitmap.array ||
        (image->format != SGL_PIXMAP_FMT_RGB565 && image->format != SGL_PIXMAP_FMT_RGB888) ||
        !opacity || !clip_to(surf, area, &clip)) return;
    const int width = rect.x2 - rect.x1 + 1, height = rect.y2 - rect.y1 + 1;
    const unsigned dx = (image->width << SGL_FIXED_SHIFT) / width;
    const unsigned dy = (image->height << SGL_FIXED_SHIFT) / height;
    const unsigned sx = (clip.x1 - rect.x1) * dx;
    if (image->format == SGL_PIXMAP_FMT_RGB888) {
        const bool rgb888 = ui_rgb888_active(surf);
        for (int y = clip.y1; y <= clip.y2; ++y) {
            const unsigned sy = ((y - rect.y1) * dy) >> SGL_FIXED_SHIFT;
            const uint8_t *row = image->bitmap.array + (size_t)sy * image->width * 3;
            unsigned pos = sx;
            if (rgb888) {
                uint8_t *dst = ui_rgb888_pixel(surf, clip.x1, y);
                if (dx == SGL_FIXED_ONE && opacity == 255) {
                    memcpy(dst, row + (pos >> SGL_FIXED_SHIFT) * 3, (size_t)(clip.x2 - clip.x1 + 1) * 3);
                    continue;
                }
                for (int x = clip.x1; x <= clip.x2; ++x, dst += 3, pos += dx) {
                    const uint8_t *src = row + (pos >> SGL_FIXED_SHIFT) * 3;
                    blend(dst, ((uint32_t)src[0] << 16) | ((uint32_t)src[1] << 8) | src[2], opacity);
                }
            } else {
                // Convert only on the existing native RGB565 drawing surfaces.
                sgl_color_t *dst = sgl_surf_get_buf(surf, clip.x1 - surf->x1, y - surf->y1);
                for (int x = clip.x1; x <= clip.x2; ++x, ++dst, pos += dx) {
                    const uint8_t *src = row + (pos >> SGL_FIXED_SHIFT) * 3;
                    const sgl_color_t pixel = sgl_rgb(src[0], src[1], src[2]);
                    *dst = opacity == 255 ? pixel : sgl_color_mixer(pixel, *dst, opacity);
                }
            }
        }
        return;
    }

    const uint16_t *pixels = (const uint16_t *)image->bitmap.array;
    for (int y = clip.y1; y <= clip.y2; ++y) {
        const unsigned row = (((y - rect.y1) * dy) >> SGL_FIXED_SHIFT) * image->width;
        uint8_t *dst = ui_rgb888_pixel(surf, clip.x1, y);
        unsigned pos = sx;
        if (low_bits) {
            for (int x = clip.x1; x <= clip.x2; ++x, dst += 3, pos += dx) {
                const unsigned index = row + (pos >> SGL_FIXED_SHIFT);
                const uint16_t pixel = pixels[index];
                const unsigned low = low_bits[index];
                const unsigned r = ((pixel >> 8) & 248) | (low >> 5);
                const unsigned g = ((pixel >> 3) & 252) | ((low >> 3) & 3);
                const unsigned b = ((pixel << 3) & 248) | (low & 7);
                blend(dst, (r << 16) | (g << 8) | b, opacity);
            }
        } else if (opacity == 255) {
            for (int x = clip.x1; x <= clip.x2; ++x, dst += 3, pos += dx)
                store_rgb(dst, expand565(pixels[row + (pos >> SGL_FIXED_SHIFT)]));
        } else {
            for (int x = clip.x1; x <= clip.x2; ++x, dst += 3, pos += dx)
                blend(dst, expand565(pixels[row + (pos >> SGL_FIXED_SHIFT)]), opacity);
        }
    }
}

bool ui_rgb888_text_begin(sgl_surf_t *surf, sgl_area_t clip)
{
#if defined(ESP_PLATFORM) && defined(SGL_PLAYER_LOCAL_BACKEND)
    if (ui_rgb888_active(surf) && display_option(DISPLAY_PPA_LYRICS) &&
        sgl_surf_clip(surf, &clip, &clip)) {
        uint8_t *mask = display_ppa_mask(surf, &clip);
        if (mask) {
            text_alpha.mask = mask;
            text_alpha.rect = clip;
            text_alpha.width = clip.x2 - clip.x1 + 1;
            text_alpha.used = false;
            memset(mask, 0, (size_t)text_alpha.width * (clip.y2 - clip.y1 + 1));
            return true;
        }
    }
#else
    (void)surf; (void)clip;
#endif
    return false;
}

void ui_rgb888_text_end(sgl_surf_t *surf, uint32_t color)
{
    uint8_t *mask = text_alpha.mask;
    text_alpha.mask = NULL;
    if (!text_alpha.used) return;
    sgl_area_t clip = text_alpha.rect;
#if defined(ESP_PLATFORM) && defined(SGL_PLAYER_LOCAL_BACKEND)
    if (display_ppa_blend(surf, &clip, color, DISPLAY_PPA_LYRICS)) return;
#endif
    for (int y = clip.y1; y <= clip.y2; ++y, mask += text_alpha.width)
        ui_rgb888_coverage(surf, clip.x1, y, mask, text_alpha.width, color);
}

void ui_rgb888_coverage(sgl_surf_t *surf, int x, int y, const uint8_t *coverage, int count, uint32_t color)
{
    if (text_alpha.mask) {
        text_alpha.used = true;
        uint8_t *dst = text_alpha_row(x, y);
        for (int i = 0; i < count; ++i)
            dst[i] = blend_channel(dst[i], coverage[i] * 255U, 255 - coverage[i]);
        return;
    }
    uint8_t *dst = ui_rgb888_pixel(surf, x, y);
    for (int i = 0; i < count; ++i, dst += 3) blend(dst, color, coverage[i]);
}

void ui_rgb888_glyph(sgl_surf_t *surf, sgl_area_t *area, int x, int baseline,
                     const sgl_font_t *font, uint32_t index, uint32_t color)
{
    /* The player fonts use uncompressed, high-nibble-first 4-bit coverage. */
    const sgl_font_table_t *glyph = &font->table[index];
    const int left = x + glyph->ofs_x;
    const int top = baseline - glyph->ofs_y - glyph->box_h;
    sgl_area_t clip = {left, top, left + glyph->box_w - 1, top + glyph->box_h - 1};
    if (!glyph->box_w || !glyph->box_h || !clip_to(surf, area, &clip)) return;
    const uint8_t *bits = font->bitmap + glyph->bitmap_index;
    for (int y = clip.y1; y <= clip.y2; ++y) {
        unsigned i = (y - top) * glyph->box_w + clip.x1 - left;
        if (text_alpha.mask) {
            text_alpha.used = true;
            uint8_t *dst = text_alpha_row(clip.x1, y);
            for (int px = clip.x1; px <= clip.x2; ++px, ++i, ++dst) {
                const unsigned packed = bits[i >> 1];
                const unsigned alpha = sgl_opa4_table[(i & 1) ? (packed & 15) : (packed >> 4)];
                *dst = blend_channel(*dst, alpha * 255U, 255 - alpha);
            }
            continue;
        }
        uint8_t *dst = ui_rgb888_pixel(surf, clip.x1, y);
        for (int px = clip.x1; px <= clip.x2; ++px, ++i, dst += 3) {
            const unsigned packed = bits[i >> 1];
            blend(dst, color, sgl_opa4_table[(i & 1) ? (packed & 15) : (packed >> 4)]);
        }
    }
}

/* Use the existing SGL geometry to rasterize icons. Only one mask row is
 * needed, with padding for the right edge of a diagonal stroke. */
static sgl_color_t shape_row[SCR_W + UINT8_MAX];

static void blend_shape_row(sgl_surf_t *surf, const sgl_surf_t *row, uint32_t color)
{
    uint8_t *dst = ui_rgb888_pixel(surf, row->x1, row->y1);
    for (unsigned i = 0; i < row->w; ++i, dst += 3) {
        const unsigned green = (ui_rgb888_color(shape_row[i]) >> 8) & 255;
        blend(dst, color, green);
    }
}

void ui_rgb888_circle(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int radius,
                      int border, sgl_color_t color)
{
    sgl_area_t clip = {x - radius, y - radius, x + radius, y + radius};
    if (!clip_to(surf, area, &clip)) return;
    sgl_surf_t row = {.x1 = clip.x1, .x2 = clip.x2, .h = 1, .buffer = shape_row,
                       .w = clip.x2 - clip.x1 + 1};
    const uint32_t rgb = ui_rgb888_color(color);
    for (int py = clip.y1; py <= clip.y2; ++py) {
        row.y1 = row.y2 = py;
        memset(shape_row, 0, row.w * sizeof(*shape_row));
        if (border) sgl_draw_fill_circle_border(&row, &clip, x, y, radius, C_WHITE, border, 255);
        else sgl_draw_fill_circle(&row, &clip, x, y, radius, C_WHITE, 255);
        blend_shape_row(surf, &row, rgb);
    }
}

void ui_rgb888_line(sgl_surf_t *surf, sgl_area_t *area, int x1, int y1, int x2, int y2,
                    uint8_t width, sgl_color_t color)
{
    sgl_area_t clip = {sgl_min(x1, x2) - width / 2, sgl_min(y1, y2) - width / 2,
                       sgl_max(x1, x2) + width - 1, sgl_max(y1, y2) + width / 2};
    if (!width || !clip_to(surf, area, &clip)) return;
    // Include the start of a diagonal up to width - 1 pixels left of the dirty rectangle.
    const int left = sgl_max(0, clip.x1 - width + 1);
    sgl_surf_t row = {.x1 = left, .x2 = clip.x2, .h = 1, .buffer = shape_row,
                       .w = clip.x2 - left + 1};
    sgl_area_t mask = {left, clip.y1, clip.x2, clip.y2};
    const uint32_t rgb = ui_rgb888_color(color);
    for (int py = clip.y1; py <= clip.y2; ++py) {
        row.y1 = row.y2 = py;
        memset(shape_row, 0, row.w * sizeof(*shape_row));
        sgl_draw_line_noaa(&row, &mask, x1, y1, x2, y2, C_WHITE, width, 255);
        uint8_t *dst = ui_rgb888_pixel(surf, clip.x1, py);
        for (int x = clip.x1; x <= clip.x2; ++x, dst += 3)
            if (shape_row[x - left].full) store_rgb(dst, rgb);
    }
}

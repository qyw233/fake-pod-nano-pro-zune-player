#include "unicode_font.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <sgl_draw.h>

#include "assets.h"
#include "ui_rgb888.h"
#ifdef SGL_PLAYER_TF_FONTS
#include "tf_font.h"
#endif

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "miniz.h"
#else
#define STBI_ONLY_ZLIB
#define STBI_SUPPORT_ZLIB
#define STBI_NO_STDIO
#define STBI_NO_THREAD_LOCALS
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

enum {
    UNITS_PER_EM = 192,
    HEADER_BYTES = 12,
    INDEX_BYTES = 5 * 0x10000,
    PAGE_BYTES = 4096,
    /* 扩大轮廓页与字形缓存且全部放 PSRAM，避免滚动中文歌单反复 zlib 解压，
     * 同时把原先在内部 DRAM .bss 里的 bitmaps[] 也移到 PSRAM，为 Wi-Fi 省出内部内存。 */
    PAGE_CACHE_COUNT = 24,
    GLYPH_CACHE_SETS = 128,
    GLYPH_CACHE_WAYS = 4,
    GLYPH_CACHE_COUNT = GLYPH_CACHE_SETS * GLYPH_CACHE_WAYS,
    GLYPH_CACHE_BUDGET = 256 * 1024,
};

typedef struct {
    const uint8_t *data, *page_table;
    size_t bytes;
    uint32_t extra_count, page_count;
} font_bank_t;

typedef struct {
    uint8_t *data;
    uint32_t number, used;
} outline_page_t;

typedef struct {
    uint32_t address, used;
    int16_t size, left, top, width, height;
    uint8_t *coverage;
} glyph_bitmap_t;

static outline_page_t pages[PAGE_CACHE_COUNT];
static glyph_bitmap_t *bitmaps;
static uint32_t page_clock, glyph_clock;
static size_t coverage_bytes;

/* 打点累加器：只读，不参与任何缓存决策。 */
static unicode_font_perf_t perf_acc;

#ifdef ESP_PLATFORM
static inline uint32_t now_us(void) { return (uint32_t)esp_timer_get_time(); }
#else
static inline uint32_t now_us(void) { return 0U; }
#endif

void unicode_font_perf_take(unicode_font_perf_t *out)
{
    if (out == NULL) return;
    *out = perf_acc;
    perf_acc = (unicode_font_perf_t){0};
}

static void *font_alloc(size_t bytes)
{
#ifdef ESP_PLATFORM
    void *data = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (data) return data;
#endif
    return malloc(bytes);
}

static uint32_t read_u16(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t read_u24(const uint8_t *p)
{
    return read_u16(p) | ((uint32_t)p[2] << 16);
}

static uint32_t read_u32(const uint8_t *p)
{
    return read_u24(p) | ((uint32_t)p[3] << 24);
}

static font_bank_t font_bank(void)
{
    size_t bytes;
    const uint8_t *data = assets_unicode_font(&bytes);
    if (bytes < HEADER_BYTES + INDEX_BYTES || memcmp(data, "SFO2", 4) != 0)
        return (font_bank_t){0};
    const uint32_t extra = read_u32(data + 4), count = read_u32(data + 8);
    const size_t index_end = HEADER_BYTES + INDEX_BYTES;
    if (extra > (bytes - index_end) / 9) return (font_bank_t){0};
    const size_t page_table = index_end + extra * 9;
    if (!count || count >= (bytes - page_table) / 4) return (font_bank_t){0};
    return (font_bank_t){data, data + page_table, bytes, extra, count};
}

#ifdef SGL_PLAYER_TF_FONTS
static size_t outline_file_bytes(const font_bank_t *bank)
{
    return read_u32(bank->page_table + 4 * bank->page_count);
}

void unicode_font_open_tf(void)
{
    const font_bank_t bank = font_bank();
    if (bank.data) {
        const size_t file_bytes = outline_file_bytes(&bank);
        if (file_bytes >= bank.bytes) tf_font_open(bank.data, bank.bytes, file_bytes);
    }
}
#endif

unicode_outline_t unicode_outline(uint32_t cp)
{
    const font_bank_t bank = font_bank();
    if (!bank.data || cp > 0x10ffff) return (unicode_outline_t){0};
    const uint8_t *entry = NULL;
    if (cp < 0x10000) {
        entry = bank.data + HEADER_BYTES + cp * 5;
    } else {
        const uint8_t *extra = bank.data + HEADER_BYTES + INDEX_BYTES;
        uint32_t lo = 0, hi = bank.extra_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint8_t *row = extra + mid * 9;
            const uint32_t codepoint = read_u32(row);
            if (cp < codepoint) hi = mid;
            else if (cp > codepoint) lo = mid + 1;
            else {
                entry = row + 4;
                break;
            }
        }
    }
    if (!entry) return (unicode_outline_t){0};
    return (unicode_outline_t){read_u24(entry), (uint16_t)read_u16(entry + 3)};
}

int unicode_advance(unicode_outline_t glyph, int size)
{
    if (!glyph.address) return size;
    return (glyph.advance * size + UNITS_PER_EM / 2) / UNITS_PER_EM;
}

static bool inflate_page(uint8_t *out, const uint8_t *input, size_t bytes)
{
    if (bytes == PAGE_BYTES) {
        memcpy(out, input, PAGE_BYTES);
        return true;
    }
#ifdef ESP_PLATFORM
    // The ROM decompressor state is too large for the UI task stack.
    static tinfl_decompressor *decoder;
    if (!decoder) decoder = font_alloc(sizeof(*decoder));
    if (!decoder) return false;
    size_t output_bytes = PAGE_BYTES;
    tinfl_init(decoder);
    const tinfl_status status = tinfl_decompress(decoder, input, &bytes, out, out, &output_bytes,
                                                TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    return status == TINFL_STATUS_DONE && output_bytes == PAGE_BYTES;
#else
    return stbi_zlib_decode_noheader_buffer((char *)out, PAGE_BYTES, (const char *)input, (int)bytes)
           == PAGE_BYTES;
#endif
}

static const uint8_t *outline_page(uint32_t number)
{
    outline_page_t *slot = &pages[0];
    for (unsigned i = 0; i < PAGE_CACHE_COUNT; ++i) {
        outline_page_t *page = &pages[i];
        if (page->used && page->number == number) {
            page->used = ++page_clock;
            return page->data;
        }
        if (page->used < slot->used) slot = page;
    }
    const font_bank_t bank = font_bank();
    if (number >= bank.page_count) return NULL;
    const uint32_t start = read_u32(bank.page_table + 4 * number);
    const uint32_t end = read_u32(bank.page_table + 4 * (number + 1));
    const size_t minimum = (size_t)(bank.page_table - bank.data) + 4 * (bank.page_count + 1);
    if (start < minimum || start >= end || end - start > PAGE_BYTES) return NULL;
#ifdef SGL_PLAYER_TF_FONTS
    if (end > outline_file_bytes(&bank)) return NULL;
    const uint8_t *input = end <= bank.bytes ? bank.data + start : tf_font_read_page(start, end - start);
    if (!input) return NULL;
#else
    if (end > bank.bytes) return NULL;
    const uint8_t *input = bank.data + start;
#endif
    if (!slot->data) slot->data = font_alloc(PAGE_BYTES);
    if (!slot->data) return NULL;
    slot->used = 0;
    perf_acc.page_loads += 1U;
    if (!inflate_page(slot->data, input, end - start)) return NULL;
    slot->number = number;
    slot->used = ++page_clock;
    return slot->data;
}

static bool read_varint(const uint8_t **cursor, const uint8_t *end, unsigned *result)
{
    unsigned value = 0;
    for (unsigned shift = 0; shift <= 14 && *cursor < end; shift += 7) {
        const uint8_t byte = *(*cursor)++;
        value |= (unsigned)(byte & 127) << shift;
        if (byte < 128) {
            *result = value;
            return true;
        }
    }
    return false;
}

static int signed_delta(unsigned value)
{
    return (value & 1) ? -(int)(value / 2) - 1 : (int)(value / 2);
}

typedef struct { int left, bottom, right, top; } outline_bounds_t;

static const uint8_t *outline_record(uint32_t address, const uint8_t **end, unsigned *count)
{
    const uint32_t position = address - 1;
    const uint8_t *page = outline_page(position / PAGE_BYTES);
    if (!page || position % PAGE_BYTES > PAGE_BYTES - 2) return NULL;
    const uint8_t *record = page + position % PAGE_BYTES;
    *count = read_u16(record);
    *end = page + PAGE_BYTES;
    return *count <= PAGE_BYTES - 2 ? record + 2 : NULL;
}

static sgl_area_t scale_bounds(outline_bounds_t bounds, float scale)
{
    return (sgl_area_t){
        (int)floorf(bounds.left * scale), (int)floorf(-bounds.top * scale),
        (int)ceilf(bounds.right * scale) - 1, (int)ceilf(-bounds.bottom * scale) - 1,
    };
}

static bool decode_outline(const uint8_t *p, const uint8_t *end, unsigned count,
                           stbtt_vertex *vertices, outline_bounds_t *bounds)
{
    if (p >= end || (*p >> 5) != 0) return false;
    int x = 0, y = 0;
    *bounds = (outline_bounds_t){INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN};
    for (unsigned i = 0; i < count; ++i) {
        if (p >= end) return false;
        const unsigned token = *p++, command = token >> 5;
        if (command > 5) return false;
        unsigned first = token & 31;
        if (first == 31) {
            if (!read_varint(&p, end, &first)) return false;
            first += 31;
        }

        // Cubic and quadratic commands store their controls before the endpoint.
        const unsigned points = command >= 4 ? command - 2 : 1;
        int px[3], py[3];
        for (unsigned j = 0; j < points; ++j) {
            unsigned dx = first, dy = 0;
            if (command == 2) {
                dx = 0;
                dy = first;
            } else if (command != 1) {
                if (j && !read_varint(&p, end, &dx)) return false;
                if (!read_varint(&p, end, &dy)) return false;
            }
            x += signed_delta(dx);
            y += signed_delta(dy);
            if (x < INT16_MIN || x > INT16_MAX || y < INT16_MIN || y > INT16_MAX)
                return false;
            px[j] = x;
            py[j] = y;
            bounds->left = sgl_min(bounds->left, x);
            bounds->right = sgl_max(bounds->right, x);
            bounds->bottom = sgl_min(bounds->bottom, y);
            bounds->top = sgl_max(bounds->top, y);
        }
        if (!vertices) continue;
        stbtt_vertex *vertex = &vertices[i];
        vertex->type = command == 0 ? STBTT_vmove : command < 4 ? STBTT_vline :
                       command == 4 ? STBTT_vcurve : STBTT_vcubic;
        vertex->x = x;
        vertex->y = y;
        if (command >= 4) {
            vertex->cx = px[0];
            vertex->cy = py[0];
        }
        if (command == 5) {
            vertex->cx1 = px[1];
            vertex->cy1 = py[1];
        }
    }
    return true;
}

static bool ensure_bitmaps(void)
{
    if (bitmaps != NULL) return true;
    bitmaps = font_alloc(sizeof(*bitmaps) * GLYPH_CACHE_COUNT);
    if (bitmaps == NULL) return false;
    memset(bitmaps, 0, sizeof(*bitmaps) * GLYPH_CACHE_COUNT);
    return true;
}

static inline unsigned glyph_set_index(uint32_t address, int size)
{
    return ((address * 2654435761U) ^ ((uint32_t)size * 40503U)) & (GLYPH_CACHE_SETS - 1U);
}

static glyph_bitmap_t *cached_bitmap(uint32_t address, int size)
{
    if (!bitmaps) return NULL;
    glyph_bitmap_t *way = &bitmaps[glyph_set_index(address, size) * GLYPH_CACHE_WAYS];
    for (unsigned i = 0; i < GLYPH_CACHE_WAYS; ++i) {
        if (way[i].address == address && way[i].size == size) return &way[i];
    }
    return NULL;
}

static glyph_bitmap_t *oldest_in_set(unsigned set)
{
    glyph_bitmap_t *base = &bitmaps[set * GLYPH_CACHE_WAYS];
    glyph_bitmap_t *oldest = &base[0];
    for (unsigned i = 1; i < GLYPH_CACHE_WAYS; ++i)
        if (base[i].used < oldest->used) oldest = &base[i];
    return oldest;
}

static void release_bitmap(glyph_bitmap_t *bitmap)
{
    coverage_bytes -= (size_t)bitmap->width * bitmap->height;
    free(bitmap->coverage);
    *bitmap = (glyph_bitmap_t){0};
}

static const glyph_bitmap_t *glyph_bitmap(uint32_t address, int size)
{
    if (!ensure_bitmaps()) return NULL;
    glyph_bitmap_t *cached = cached_bitmap(address, size);
    if (cached) {
        cached->used = ++glyph_clock;
        perf_acc.hits += 1U;
        return cached;
    }

    perf_acc.misses += 1U;
    const uint32_t raster_t0 = now_us();
    const glyph_bitmap_t *produced = NULL;
    unsigned count;
    const uint8_t *end;
    const uint8_t *record = outline_record(address, &end, &count);
    if (!record) goto raster_done;
    glyph_bitmap_t result = {.address = address, .size = (int16_t)size, .used = ++glyph_clock};
    if (count) {
        stbtt_vertex *vertices = font_alloc(count * sizeof(*vertices));
        if (!vertices) goto raster_done;
        outline_bounds_t bounds;
        if (!decode_outline(record, end, count, vertices, &bounds)) {
            free(vertices);
            goto raster_done;
        }
        const float scale = (float)size / UNITS_PER_EM;
        const sgl_area_t box = scale_bounds(bounds, scale);
        result.left = box.x1;
        result.top = box.y1;
        result.width = box.x2 - box.x1 + 1;
        result.height = box.y2 - box.y1 + 1;
        const size_t pixels = (size_t)result.width * result.height;
        if (pixels > GLYPH_CACHE_BUDGET) {
            free(vertices);
            goto raster_done;
        }
        if (pixels) {
            while (coverage_bytes + pixels > GLYPH_CACHE_BUDGET) {
                glyph_bitmap_t *old = NULL;
                for (unsigned i = 0; i < GLYPH_CACHE_COUNT; ++i) {
                    glyph_bitmap_t *bitmap = &bitmaps[i];
                    if (bitmap->coverage && (!old || bitmap->used < old->used)) old = bitmap;
                }
                if (!old) break;
                release_bitmap(old);
            }
            result.coverage = font_alloc(pixels);
            if (!result.coverage) {
                free(vertices);
                goto raster_done;
            }
            memset(result.coverage, 0, pixels);
            stbtt__bitmap mask = {result.width, result.height, result.width, result.coverage};
            stbtt_Rasterize(&mask, 0.25f, vertices, count, scale, scale, 0.0f, 0.0f,
                            result.left, result.top, 1, NULL);
        }
        free(vertices);
    }

    glyph_bitmap_t *slot = oldest_in_set(glyph_set_index(address, size));
    release_bitmap(slot);
    *slot = result;
    coverage_bytes += (size_t)slot->width * slot->height;
    produced = slot;

raster_done:
    perf_acc.raster_us += now_us() - raster_t0;
    return produced;
}

static sgl_area_t missing_bounds(int x, int baseline, int size)
{
    const int left = x + size / 8;
    const int right = x + size - size / 8 - 1;
    return (sgl_area_t){left, baseline - (right - left), right, baseline};
}

static void draw_missing(sgl_surf_t *surface, sgl_area_t *area, int x, int baseline,
                         int size, sgl_color_t color)
{
    const sgl_area_t box = missing_bounds(x, baseline, size);
    const int left = box.x1, right = box.x2, top = box.y1;
    if (ui_rgb888_active(surface)) {
        const uint32_t rgb = ui_rgb888_color(color);
        ui_rgb888_fill(surface, area, (sgl_area_t){left, top, right, top}, rgb, 255);
        ui_rgb888_fill(surface, area, (sgl_area_t){left, baseline, right, baseline}, rgb, 255);
        ui_rgb888_fill(surface, area, (sgl_area_t){left, top + 1, left, baseline - 1}, rgb, 255);
        ui_rgb888_fill(surface, area, (sgl_area_t){right, top + 1, right, baseline - 1}, rgb, 255);
        return;
    }
    sgl_draw_fill_hline(surface, area, top, left, right, 1, color, 255);
    sgl_draw_fill_hline(surface, area, baseline, left, right, 1, color, 255);
    sgl_draw_fill_vline(surface, area, left, top + 1, baseline - 1, 1, color, 255);
    sgl_draw_fill_vline(surface, area, right, top + 1, baseline - 1, 1, color, 255);
}

void unicode_warm(unicode_outline_t glyph, int size)
{
    if (glyph.address && size > 0) (void)glyph_bitmap(glyph.address, size);
}

bool unicode_ink_bounds(unicode_outline_t glyph, int size, sgl_area_t *bounds)
{
    if (!glyph.address) {
        *bounds = missing_bounds(0, 0, size);
        return true;
    }
    const glyph_bitmap_t *bitmap = cached_bitmap(glyph.address, size);
    if (bitmap) {
        *bounds = (sgl_area_t){bitmap->left, bitmap->top, bitmap->left + bitmap->width - 1,
                               bitmap->top + bitmap->height - 1};
        return true;
    }

    unsigned count;
    const uint8_t *end;
    const uint8_t *record = outline_record(glyph.address, &end, &count);
    outline_bounds_t outline;
    if (!record || (count && !decode_outline(record, end, count, NULL, &outline))) return false;
    /* Include the placeholder in case coverage allocation fails during paint. */
    *bounds = missing_bounds(0, 0, size);
    if (count) {
        sgl_area_t box = scale_bounds(outline, (float)size / UNITS_PER_EM);
        sgl_area_selfmerge(bounds, &box);
    }
    return true;
}

void unicode_draw(sgl_surf_t *surface, sgl_area_t *area, int x, int baseline,
                  int size, unicode_outline_t glyph, sgl_color_t color)
{
    if (x - size > area->x2 || x + unicode_advance(glyph, size) + size < area->x1) return;
    const glyph_bitmap_t *bitmap = glyph.address ? glyph_bitmap(glyph.address, size) : NULL;
    if (!bitmap) {
        draw_missing(surface, area, x, baseline, size, color);
        return;
    }
    if (!bitmap->coverage) return;

    const int left = x + bitmap->left, top = baseline + bitmap->top;
    sgl_area_t bounds = {left, top, left + bitmap->width - 1, top + bitmap->height - 1};
    sgl_area_t clip = SGL_AREA_MAX;
    sgl_surf_clip_area_return(surface, area, &clip);
    if (!sgl_area_selfclip(&clip, &bounds)) return;
    if (ui_rgb888_active(surface)) {
        const uint32_t rgb = ui_rgb888_color(color);
        for (int y = clip.y1; y <= clip.y2; ++y) {
            const uint8_t *alpha = bitmap->coverage + (y - top) * bitmap->width + clip.x1 - left;
            ui_rgb888_coverage(surface, clip.x1, y, alpha, clip.x2 - clip.x1 + 1, rgb);
        }
        return;
    }
    for (int y = clip.y1; y <= clip.y2; ++y) {
        sgl_color_t *dst = sgl_surf_get_buf(surface, clip.x1 - surface->x1, y - surface->y1);
        const uint8_t *alpha = bitmap->coverage + (y - top) * bitmap->width + clip.x1 - left;
        for (int px = clip.x1; px <= clip.x2; ++px, ++dst, ++alpha) {
            if (*alpha != 0) *dst = *alpha == 255 ? color : sgl_color_mixer(color, *dst, *alpha);
        }
    }
}

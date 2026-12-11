#include "display_accel.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <sgl.h>
#include "driver/ppa.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#if PLAYER_DEFAULT_PPA_COVER_SCALE
#include "esp_cache.h"
#include "album_layout.h"
#endif

static atomic_uint options =
    (PLAYER_DEFAULT_PPA_LYRICS ? DISPLAY_PPA_LYRICS : 0) |
    (PLAYER_DEFAULT_PPA_SCRIMS ? DISPLAY_PPA_SCRIMS : 0) |
    (PLAYER_DEFAULT_PPA_COVER_SCALE ? DISPLAY_PPA_COVER_SCALE : 0) |
    (PLAYER_DEFAULT_FULL_LYRIC_BACKDROP ? DISPLAY_FULL_LYRIC_BACKDROP : 0);

unsigned display_options(void) { return atomic_load_explicit(&options, memory_order_relaxed); }
bool display_option(unsigned flag) { return (display_options() & flag) != 0; }
void display_set_options(unsigned flags) { atomic_store_explicit(&options, flags, memory_order_relaxed); }

static sgl_surf_t *target;
static size_t target_bytes;
static ppa_client_handle_t blend_client;
static uint8_t *mask;
static size_t mask_bytes;
static bool blend_failed;
static unsigned logged_features;

void display_ppa_frame(sgl_surf_t *surface, size_t buffer_bytes)
{
    target = surface;
    target_bytes = buffer_bytes;
}

bool display_ppa_album_preview(sgl_surf_t *surface, const sgl_area_t *clip,
                               const sgl_area_t *rect, const uint8_t *pixels, unsigned side)
{
#if PLAYER_DEFAULT_PPA_COVER_SCALE
    if (surface != target || !display_option(DISPLAY_PPA_COVER_SCALE) ||
        (side != 64 && side != ALBUM_THUMB_SIDE) || rect->x1 < clip->x1 || rect->y1 < clip->y1 ||
        rect->x2 > clip->x2 || rect->y2 > clip->y2 || rect->x1 < surface->x1 || rect->y1 < surface->y1 ||
        rect->x2 > surface->x2 || rect->y2 > surface->y2) return false;

    static ppa_client_handle_t preview_scaler;
    if (!preview_scaler) {
        const ppa_client_config_t cfg = {.oper_type = PPA_OPERATION_SRM};
        if (ppa_register_client(&cfg, &preview_scaler) != ESP_OK) return false;
    }
    const unsigned x = rect->x1 - surface->x1, y = rect->y1 - surface->y1;
    // The PPA invalidates the destination cache lines. Write back adjacent
    // CPU-drawn pixels sharing those lines before submitting the RGB565 blit.
    sgl_color_t *dst = surface->buffer + y * surface->w + x;
    const size_t bytes = ((ALBUM_GRID_SIDE - 1U) * surface->w + ALBUM_GRID_SIDE) * sizeof(*dst);
    if (esp_cache_msync(dst, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED) != ESP_OK)
        return false;
    const float scale = (float)ALBUM_GRID_SIDE / side;
    const ppa_srm_oper_config_t cfg = {
        .in = {.buffer = pixels, .pic_w = side, .pic_h = side, .block_w = side, .block_h = side,
               .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .out = {.buffer = surface->buffer, .buffer_size = target_bytes,
                .pic_w = surface->w, .pic_h = surface->h, .block_offset_x = x, .block_offset_y = y,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565},
        .scale_x = scale, .scale_y = scale, .mode = PPA_TRANS_MODE_BLOCKING,
    };
    return ppa_do_scale_rotate_mirror(preview_scaler, &cfg) == ESP_OK;
#else
    (void)surface;
    (void)clip;
    (void)rect;
    (void)pixels;
    (void)side;
    return false;
#endif
}

uint8_t *display_ppa_mask(sgl_surf_t *surface, const sgl_area_t *rect)
{
    if (surface != target || blend_failed) return NULL;
    const size_t bytes = (size_t)(rect->x2 - rect->x1 + 1) * (rect->y2 - rect->y1 + 1);
    if (bytes < 256 || bytes > target_bytes / 3) return NULL;
    if (!blend_client) {
        const ppa_client_config_t cfg = {.oper_type = PPA_OPERATION_BLEND};
        if (ppa_register_client(&cfg, &blend_client) != ESP_OK) return NULL;
    }
    if (bytes > mask_bytes) {
        const size_t capacity = (target_bytes / 3 + 63U) & ~(size_t)63U;
        uint8_t *allocated = heap_caps_aligned_alloc(64, capacity, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!allocated) return NULL;
        free(mask);
        mask = allocated;
        mask_bytes = capacity;
    }
    return mask;
}

bool display_ppa_blend(sgl_surf_t *surface, const sgl_area_t *rect, uint32_t rgb, unsigned feature)
{
    const unsigned width = rect->x2 - rect->x1 + 1, height = rect->y2 - rect->y1 + 1;
    const unsigned x = rect->x1 - surface->x1, y = rect->y1 - surface->y1;
    const unsigned strip_height = surface->y2 - surface->y1 + 1;
    const ppa_blend_oper_config_t blend = {
        .in_bg = {.buffer = surface->buffer, .pic_w = surface->w, .pic_h = strip_height,
                  .block_w = width, .block_h = height, .block_offset_x = x, .block_offset_y = y,
                  .blend_cm = PPA_BLEND_COLOR_MODE_RGB888},
        .in_fg = {.buffer = mask, .pic_w = width, .pic_h = height, .block_w = width, .block_h = height,
                  .blend_cm = PPA_BLEND_COLOR_MODE_A8},
        .out = {.buffer = surface->buffer, .buffer_size = target_bytes,
                .pic_w = surface->w, .pic_h = strip_height, .block_offset_x = x, .block_offset_y = y,
                .blend_cm = PPA_BLEND_COLOR_MODE_RGB888},
        // PPA's BGR24 mode blends both RGB wire-order buffers byte for byte.
        .fg_fix_rgb_val = {.b = rgb >> 16, .g = (rgb >> 8) & 255, .r = rgb & 255},
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    const esp_err_t result = ppa_do_blend(blend_client, &blend);
    if (result == ESP_OK) {
        if (!(logged_features & feature)) {
            logged_features |= feature;
            ESP_LOGI("display_ppa", "PPA %s blend active", feature == DISPLAY_PPA_LYRICS ? "lyrics" : "scrim");
        }
        return true;
    }
    blend_failed = true;
    ESP_LOGW("display_ppa", "PPA blend unavailable, using software (%s)", esp_err_to_name(result));
    return false;
}

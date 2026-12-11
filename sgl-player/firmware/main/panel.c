#include "panel.h"
#include "app.h"

#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "frame_probe.h"
#include "esp_lcd_co5300.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sgl.h"
#include "board.h"
#include "ui.h"
#include "ui_rgb888.h"
#ifdef SGL_PLAYER_DIAG_LYRIC_CLOCK_40MHZ
#include <stdatomic.h>
#include "model.h"
#endif
#ifdef SGL_PLAYER_LOCAL_BACKEND
#include "display_accel.h"
#endif

enum {
#ifdef SGL_PLAYER_DIAG_LCD_40MHZ
    LCD_CLOCK_MHZ = 40,
#else
    LCD_CLOCK_MHZ = CONFIG_PLAYER_LCD_CLOCK_MHZ,
#endif
    STRIP_ROWS = CONFIG_PLAYER_LCD_STRIP_ROWS & ~1,
    X_GAP = 10,
    QSPI_WRITE_CMD = 0x02000000,
    QSPI_WRITE_COLOR = 0x32000000,
    COLMOD_RGB565 = 0x55,
    COLMOD_RGB888 = 0x77,
    LYRIC_CACHE_ROWS = LYRIC_VIEW_BOTTOM - LYRIC_VIEW_TOP,
};

_Static_assert(sizeof(sgl_color_t) == 2, "CO5300 rendering requires RGB565");

static const char *TAG = "panel";
static esp_lcd_panel_handle_t panel;
static esp_lcd_panel_io_handle_t panel_io;
static SemaphoreHandle_t dma_done;
static SemaphoreHandle_t te_edge;
static bool pending;
static bool first_strip;
static bool interactive;
static bool display_on = true;
static bool panel_rgb888;
static DMA_ATTR __attribute__((aligned(128))) struct {
    _Alignas(128) sgl_color_t pixels[SCR_W * STRIP_ROWS];
} buffers[2];

/* 打点累加器：只读，不影响任何刷新决策。 */
static panel_perf_t perf_acc;
static panel_perf_t perf_last;

static inline uint32_t now_us(void) { return (uint32_t)esp_timer_get_time(); }

/* CO5300 QSPI panel register settings for the reference 460x460 glass.
 * The driver takes care of QSPI command opcodes and per-strip address windows.
 */
static const co5300_lcd_init_cmd_t init_commands[] = {
    {0xFE, (const uint8_t[]){0x00}, 1, 0},
    {0xC4, (const uint8_t[]){0x80}, 1, 0},
    {LCD_CMD_COLMOD, (const uint8_t[]){COLMOD_RGB565}, 1, 0},
    {0x35, (const uint8_t[]){0x00}, 1, 0},
    {0x53, (const uint8_t[]){0x20}, 1, 0},
    {0x51, (const uint8_t[]){0x00}, 1, 0},
    {0x63, (const uint8_t[]){0xFF}, 1, 0},
    {0x2A, (const uint8_t[]){0x00, 0x0A, 0x01, 0xD5}, 4, 0},
    {0x2B, (const uint8_t[]){0x00, 0x00, 0x01, 0xCB}, 4, 0},
    {0x11, NULL, 0, 60},
    {0x29, NULL, 0, 20},
};

static bool color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *event,
                       void *context)
{
    (void)io;
    (void)event;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(context, &woken);
    return woken == pdTRUE;
}

static void vsync(void *context)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(context, &woken);
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void wait_dma(void)
{
    if (!pending) {
        return;
    }
    if (xSemaphoreTake(dma_done, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGE(TAG, "LCD DMA timed out");
        abort();
    }
    pending = false;
    sgl_fbdev_flush_ready();
}

/* RGB565 双字节翻转：按 32 位一次处理两个像素。
 * 数据非 4 字节对齐时退回逐像素，保证任何条带都能正确发送。 */
static inline void swap_rgb565(sgl_color_t *pixels, size_t count)
{
    if (((uintptr_t)pixels & 3U) == 0U && count > 1U) {
        uint32_t *words = (uint32_t *)pixels;
        const size_t pairs = count / 2U;
        uint32_t *last = words + pairs;

        for (uint32_t *w = words; w < last; ++w) {
            const uint32_t v = *w;
            *w = ((v & 0x00FF00FFU) << 8) | ((v & 0xFF00FF00U) >> 8);
        }
        if (count & 1U) {
            sgl_color_t *tail = &pixels[count - 1U];
            tail->full = __builtin_bswap16(tail->full);
        }
        return;
    }
    for (size_t i = 0; i < count; ++i) pixels[i].full = __builtin_bswap16(pixels[i].full);
}

/* ------------------------------------------------------ 视口缓存（平移用） --
 * 一块 PSRAM 缓冲供 RGB565 视口环、RGB888 歌词滚动区和音量遮罩复用。
 * 用作视口环时按 QSPI 总线大端序存放，不含滚动条。
 * 整屏重画时 ring_ready=false，按行 y 直接写入 ring[y*SCR_W]；
 * 帧提交后将 [ring_top, ring_top+ring_h) 原地切为环形映射：
 *   ring_row(y) = ring[(ring_top + (ring_base + y - ring_top) % ring_h) * SCR_W]
 * 视口外边界行仍保留在 ring[y*SCR_W]，供偶数对齐局部刷屏使用。 */
static sgl_color_t *ring;
static bool ring_has_rgb888;
static bool full_backdrop_requested;
static size_t ring_bytes;
static int lyric_cache_top = LYRIC_VIEW_TOP;
static int lyric_cache_rows = LYRIC_CACHE_ROWS;
static int ring_top;
static int ring_h;
static int ring_base;
static bool ring_ready;
static int blit_index;
static bool volume_backdrop_ready;
static size_t volume_backdrop_written;
static struct {
    uintptr_t artwork;
    uint16_t width, height;
    uint8_t format;
    int track, accent;
    int rows;
} lyric_backdrop;
static struct {
    int asset_id;
    int rows;
} home_backdrop = {.asset_id = -1, .rows = 0};

static size_t rgb888_row_bytes(const sgl_area_t *area)
{
    return (size_t)(area->x2 - area->x1 + 1) * 3;
}

static size_t rgb888_area_bytes(const sgl_area_t *area)
{
    return rgb888_row_bytes(area) * (area->y2 - area->y1 + 1);
}

bool panel_volume_backdrop_ready(void) { return volume_backdrop_ready; }

/* The volume HUD owns the view while open, so its two changing controls can
 * reuse the viewport allocation for their dimmed backgrounds. */
bool panel_volume_backdrop(sgl_surf_t *surf, sgl_area_t *area, bool restore)
{
    if (!ring || !ui_rgb888_active(surf) || (restore && !volume_backdrop_ready)) return false;
    const sgl_area_t *const regions[] = {&volume_value_area, &volume_bars_area};
    uint8_t *cache = (uint8_t *)ring;
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(regions); ++i) {
        const sgl_area_t *region = regions[i];
        sgl_area_t clip = *region;
        if (sgl_area_selfclip(&clip, area)) {
            const size_t row_bytes = rgb888_row_bytes(region);
            const size_t bytes = rgb888_row_bytes(&clip);
            if (restore && (clip.x1 != area->x1 || clip.y1 != area->y1 ||
                            clip.x2 != area->x2 || clip.y2 != area->y2)) return false;
            for (int y = clip.y1; y <= clip.y2; ++y) {
                uint8_t *pixels = ui_rgb888_pixel(surf, clip.x1, y);
                uint8_t *backdrop = cache + (y - region->y1) * row_bytes + (clip.x1 - region->x1) * 3;
                if (restore) memcpy(pixels, backdrop, bytes);
                else memcpy(backdrop, pixels, bytes);
            }
            if (restore) return true;
            panel_lyric_backdrop_invalidate();
            panel_home_backdrop_invalidate();
            volume_backdrop_written += rgb888_area_bytes(&clip);
        }
        cache += rgb888_area_bytes(region);
    }
    return false;
}

void panel_lyric_backdrop_invalidate(void)
{
    lyric_backdrop.rows = 0;
}

bool panel_home_backdrop_ready(void)
{
    return ring != NULL && ring_bytes >= (size_t)SCR_W * SCR_H * 3U && home_backdrop.rows == SCR_H;
}

void panel_home_backdrop_invalidate(void)
{
    home_backdrop.rows = 0;
}

void panel_home_backdrop(sgl_surf_t *surf, sgl_area_t *area, int asset_id,
                         void (*paint)(sgl_surf_t *, sgl_area_t *, int))
{
    const size_t full_bytes = (size_t)SCR_W * SCR_H * 3U;
    if (!ring || ring_bytes < full_bytes || !ui_rgb888_active(surf) ||
        app_volume_visible() || ui_offset() != 0) {
        paint(surf, area, asset_id);
        return;
    }
    if (home_backdrop.asset_id != asset_id) {
        home_backdrop.asset_id = asset_id;
        home_backdrop.rows = 0;
    }
    const bool full_width = area->x1 == 0 && area->x2 == SCR_W - 1;
    uint8_t *cache = (uint8_t *)ring + ((size_t)area->y1 * SCR_W + area->x1) * 3U;
    if (home_backdrop.rows == SCR_H) {
        if (full_width) {
            memcpy(ui_rgb888_pixel(surf, 0, area->y1), cache, rgb888_area_bytes(area));
        } else {
            const size_t row_bytes = rgb888_row_bytes(area);
            for (int y = area->y1; y <= area->y2; ++y, cache += SCR_W * 3U) {
                memcpy(ui_rgb888_pixel(surf, area->x1, y), cache, row_bytes);
            }
        }
        return;
    }

    paint(surf, area, asset_id);
    if (full_width && area->y1 == home_backdrop.rows) {
        ring_ready = false;
        volume_backdrop_ready = false;
        panel_lyric_backdrop_invalidate();
        memcpy(cache, ui_rgb888_pixel(surf, 0, area->y1), rgb888_area_bytes(area));
        home_backdrop.rows = area->y2 + 1;
    }
}

void panel_lyric_backdrop(sgl_surf_t *surf, sgl_area_t *area, const sgl_pixmap_t *cover,
                          int track, int accent,
                          void (*paint)(sgl_surf_t *, sgl_area_t *, const sgl_pixmap_t *))
{
    if (!ring_has_rgb888 || !ui_rgb888_active(surf) || app_volume_visible()) {
        paint(surf, area, cover);
        return;
    }
    const uintptr_t artwork = cover ? (uintptr_t)cover->bitmap.array : 0;
    const uint16_t width = cover ? cover->width : 0;
    const uint16_t height = cover ? cover->height : 0;
    const uint8_t format = cover ? cover->format : 0;
    if (lyric_backdrop.artwork != artwork || lyric_backdrop.width != width ||
        lyric_backdrop.height != height || lyric_backdrop.format != format || lyric_backdrop.track != track ||
        lyric_backdrop.accent != accent) {
        lyric_backdrop.artwork = artwork;
        lyric_backdrop.width = width;
        lyric_backdrop.height = height;
        lyric_backdrop.format = format;
        lyric_backdrop.track = track;
        lyric_backdrop.accent = accent;
        panel_lyric_backdrop_invalidate();
    }
    sgl_area_t cached = *area;
    cached.y1 = sgl_max(area->y1, lyric_cache_top);
    cached.y2 = sgl_min(area->y2, lyric_cache_top + lyric_cache_rows - 1);
    if (cached.y1 > cached.y2) {
        paint(surf, area, cover);
        return;
    }

    uint8_t *cache = (uint8_t *)ring + ((size_t)(cached.y1 - lyric_cache_top) * SCR_W + area->x1) * 3;
    const bool full_width = area->x1 == 0 && area->x2 == SCR_W - 1;
    if (lyric_backdrop.rows == lyric_cache_rows) {
        if (area->y1 < cached.y1) {
            sgl_area_t above = {area->x1, area->y1, area->x2, cached.y1 - 1};
            paint(surf, &above, cover);
        }
        if (area->y2 > cached.y2) {
            sgl_area_t below = {area->x1, cached.y2 + 1, area->x2, area->y2};
            paint(surf, &below, cover);
        }
        if (full_width) {
            memcpy(ui_rgb888_pixel(surf, 0, cached.y1), cache, rgb888_area_bytes(&cached));
        } else {
            const size_t row_bytes = rgb888_row_bytes(area);
            for (int y = cached.y1; y <= cached.y2; ++y, cache += SCR_W * 3)
                memcpy(ui_rgb888_pixel(surf, area->x1, y), cache, row_bytes);
        }
        return;
    }

    paint(surf, area, cover);
    /* Capture the lyric rows before any text is drawn. */
    if (full_width && cached.y1 == lyric_cache_top + lyric_backdrop.rows) {
        ring_ready = false;
        volume_backdrop_ready = false;
        panel_home_backdrop_invalidate();
        memcpy(cache, ui_rgb888_pixel(surf, 0, cached.y1), rgb888_area_bytes(&cached));
        lyric_backdrop.rows = cached.y2 - lyric_cache_top + 1;
    }
}

bool panel_view_ready(void)
{
    return ring != NULL && ring_ready && ring_h > 0;
}

bool panel_view_matches(int top, int bottom)
{
    return panel_view_ready() && ring_top == top && ring_top + ring_h == bottom;
}

static bool prefer_full_backdrop(void)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    return display_option(DISPLAY_FULL_LYRIC_BACKDROP);
#else
    return false;
#endif
}

static void panel_configure_cache(bool full)
{
    const size_t view_bytes = (size_t)SCR_W * SCR_H * sizeof(sgl_color_t);
    const size_t lyric_bytes = (size_t)SCR_W * LYRIC_CACHE_ROWS * 3;
    const size_t full_bytes = (size_t)SCR_W * SCR_H * 3;
    const size_t preferred = full_bytes;
    full_backdrop_requested = full;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (ring && preferred != ring_bytes) {
        sgl_color_t *resized = heap_caps_realloc(ring, preferred, MALLOC_CAP_SPIRAM);
        if (resized) {
            ring = resized;
            ring_bytes = preferred;
        }
    }
#endif
    if (!ring) {
        ring_bytes = preferred;
        ring = heap_caps_malloc(ring_bytes, MALLOC_CAP_SPIRAM);
        if (!ring && lyric_bytes > view_bytes) {
            ring_bytes = lyric_bytes;
            ring = heap_caps_malloc(ring_bytes, MALLOC_CAP_SPIRAM);
        }
        if (!ring) {
            ring_bytes = view_bytes;
            ring = heap_caps_malloc(ring_bytes, MALLOC_CAP_SPIRAM);
        }
    }
    const bool full_ready = full && ring && ring_bytes >= full_bytes;
    ring_has_rgb888 = ring && ring_bytes >= lyric_bytes;
    lyric_cache_top = full_ready ? 0 : LYRIC_VIEW_TOP;
    lyric_cache_rows = full_ready ? SCR_H : LYRIC_CACHE_ROWS;
    panel_view_begin_full();
    panel_lyric_backdrop_invalidate();
    panel_home_backdrop_invalidate();
    if (full && !full_ready) {
        ESP_LOGW(TAG, "Full lyric backdrop allocation unavailable");
    }
    ESP_LOGI(TAG, "shared display cache: %u bytes in PSRAM", (unsigned)(ring ? ring_bytes : 0));
}

bool panel_view_alloc(void)
{
    if (!ring) panel_configure_cache(prefer_full_backdrop());
    return ring != NULL;
}

static inline sgl_color_t *ring_row_any(int y)
{
    if (ring_ready && y >= ring_top && y < ring_top + ring_h) {
        const int j = ring_base + (y - ring_top);
        return ring + (size_t)(ring_top + (j % ring_h)) * SCR_W;
    }
    return ring + (size_t)y * SCR_W;
}

/* 把已经转为总线字节序、且未叠滚动条的条带写入单块 ring 缓存。 */
static void cache_store_bus(const sgl_area_t *area, const sgl_color_t *pixels)
{
    if (ring == NULL) {
        return;
    }
    panel_lyric_backdrop_invalidate();
    panel_home_backdrop_invalidate();
    const int w = area->x2 - area->x1 + 1;
    const int h = area->y2 - area->y1 + 1;

    for (int r = 0; r < h; ++r) {
        const int y = area->y1 + r;
        const sgl_color_t *src = pixels + (size_t)r * (size_t)w;
        sgl_color_t *dst = ring_row_any(y) + area->x1;

        memcpy(dst, src, (size_t)w * sizeof(sgl_color_t));
    }
}

void panel_view_begin_full(void)
{
    ring_ready = false;
    ring_base = 0;
    volume_backdrop_ready = false;
}

void panel_view_commit(int top, int bottom)
{
    if (ring == NULL) {
        ring_ready = false;
        return;
    }
    if (top < 0) top = 0;
    if (bottom > SCR_H) bottom = SCR_H;
    if (bottom <= top) {
        ring_ready = false;
        return;
    }
    ring_top = top;
    ring_h = bottom - top;
    ring_base = 0;
    ring_ready = true;
}

void panel_view_invalidate(void) { ring_ready = false; }

void panel_view_scroll(int dy)
{
    if (!ring_ready || ring_h <= 0) {
        return;
    }
    int base = (ring_base + dy) % ring_h;

    if (base < 0) base += ring_h;
    ring_base = base;
}

/* 复用内部 SRAM 的空闲 DMA 条带缓冲做补画草稿区，零额外内存开销。 */
sgl_color_t *panel_scratch_buf(int *max_rows)
{
    wait_dma();
    if (max_rows != NULL) *max_rows = STRIP_ROWS;
    return buffers[0].pixels;
}

/* 把内部 SRAM 中画好的新露出条带（自然序）原地翻成总线序，再顺序写入 PSRAM 环。 */
void panel_view_store_rows(int y0, int rows, sgl_color_t *src_native)
{
    if (ring == NULL || !ring_ready || rows <= 0) {
        return;
    }
    const uint32_t t_swap = now_us();
    swap_rgb565(src_native, (size_t)rows * SCR_W);
    perf_acc.swap_us += now_us() - t_swap;

    const size_t row_bytes = (size_t)SCR_W * sizeof(sgl_color_t);
    for (int r = 0; r < rows; ++r) {
        const int y = y0 + r;
        if (y >= ring_top && y < ring_top + ring_h) {
            memcpy(ring_row_any(y), src_native + (size_t)r * SCR_W, row_bytes);
        }
    }
}

/* 滚动条由面板在总线序缓冲上直接合成：缓存里永远不含滚动条像素。 */
static void overlay_scrollbar_bus(const sgl_area_t *area, sgl_color_t *pixels)
{
    int bx, by, bw, bh;
    sgl_color_t color;

    if (!app_scrollbar_rect(&bx, &by, &bw, &bh, &color)) return;

    const int x0 = bx > area->x1 ? bx : area->x1;
    const int x1 = (bx + bw - 1) < area->x2 ? (bx + bw - 1) : area->x2;
    const int y0 = by > area->y1 ? by : area->y1;
    const int y1 = (by + bh - 1) < area->y2 ? (by + bh - 1) : area->y2;
    const int stride = area->x2 - area->x1 + 1;

    if (x0 > x1 || y0 > y1) return;
    color.full = __builtin_bswap16(color.full);
    for (int y = y0; y <= y1; ++y) {
        sgl_color_t *dst =
            pixels + (size_t)(y - area->y1) * (size_t)stride + (x0 - area->x1);
        for (int x = x0; x <= x1; ++x) *dst++ = color;
    }
}

static void overlay_scrollbar_rgb888(const sgl_area_t *area, uint8_t *pixels)
{
    int bx, by, bw, bh;
    sgl_color_t color;

    if (!app_scrollbar_rect(&bx, &by, &bw, &bh, &color)) return;

    const int x0 = bx > area->x1 ? bx : area->x1;
    const int x1 = (bx + bw - 1) < area->x2 ? (bx + bw - 1) : area->x2;
    const int y0 = by > area->y1 ? by : area->y1;
    const int y1 = (by + bh - 1) < area->y2 ? (by + bh - 1) : area->y2;
    const int stride = area->x2 - area->x1 + 1;

    if (x0 > x1 || y0 > y1) return;
    const uint32_t rgb = ui_rgb888_color(color);
    const uint8_t r = (uint8_t)(rgb >> 16);
    const uint8_t g = (uint8_t)(rgb >> 8);
    const uint8_t b = (uint8_t)rgb;
    for (int y = y0; y <= y1; ++y) {
        uint8_t *dst =
            pixels + ((size_t)(y - area->y1) * (size_t)stride + (size_t)(x0 - area->x1)) * 3U;
        for (int x = x0; x <= x1; ++x, dst += 3) {
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
        }
    }
}

static void write_panel_param(uint8_t cmd, const uint8_t *data, size_t bytes)
{
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(panel_io, QSPI_WRITE_CMD | (cmd << 8), data, bytes));
}

#ifdef SGL_PLAYER_DIAG_LYRIC_CLOCK_40MHZ
static _Atomic(TaskHandle_t) clock_switch_task;
static uint32_t selected_clock_hz = LCD_CLOCK_MHZ * 1000000U;
static int switched_clock_khz;

esp_err_t __real_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *trans);

esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *trans)
{
    const TaskHandle_t owner = atomic_load_explicit(&clock_switch_task, memory_order_acquire);
    if (owner == NULL || owner != xTaskGetCurrentTaskHandle()) {
        return __real_spi_device_polling_transmit(dev, trans);
    }

    trans->override_freq_hz = selected_clock_hz;
    const esp_err_t result = __real_spi_device_polling_transmit(dev, trans);
    if (result == ESP_OK) (void)spi_device_get_actual_freq(dev, &switched_clock_khz);
    return result;
}

static void select_panel_clock(bool lyrics)
{
    // Keep the normal device predivider and halve the 80 MHz peripheral clock.
    const uint32_t hz = lyrics ? 40000000U : LCD_CLOCK_MHZ * 1000000U;
    if (hz == selected_clock_hz) return;
    selected_clock_hz = hz;
    switched_clock_khz = 0;

    // esp_lcd exposes no runtime clock setter. Limit the override to the
    // command-only NOP on this task and let IDF retain it for later transfers.
    atomic_store_explicit(&clock_switch_task, xTaskGetCurrentTaskHandle(), memory_order_release);
    write_panel_param(LCD_CMD_NOP, NULL, 0);
    atomic_store_explicit(&clock_switch_task, NULL, memory_order_release);

    if (switched_clock_khz == (int)(hz / 1000U)) {
        ESP_LOGI(TAG, "QSPI clock %d kHz (%s)", switched_clock_khz, lyrics ? "lyrics" : "normal");
    } else {
        ESP_LOGW(TAG, "QSPI clock requested %u kHz, got %d kHz", (unsigned)(hz / 1000U),
                 switched_clock_khz);
    }
}
#endif

static void set_panel_rgb888(bool enabled)
{
    if (panel_rgb888 == enabled) return;
    const uint8_t colmod = enabled ? COLMOD_RGB888 : COLMOD_RGB565;
    write_panel_param(LCD_CMD_COLMOD, &colmod, sizeof(colmod));
    panel_rgb888 = enabled;
}

static void write_rgb888_strip(const sgl_area_t *area, const void *pixels, size_t bytes)
{
    const uint16_t x1 = area->x1 + X_GAP;
    const uint16_t x2 = area->x2 + X_GAP;
    const uint16_t y1 = area->y1;
    const uint16_t y2 = area->y2;
    const uint8_t columns[] = {x1 >> 8, x1 & 0xff, x2 >> 8, x2 & 0xff};
    const uint8_t rows[] = {y1 >> 8, y1 & 0xff, y2 >> 8, y2 & 0xff};
    write_panel_param(LCD_CMD_CASET, columns, sizeof(columns));
    write_panel_param(LCD_CMD_RASET, rows, sizeof(rows));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(panel_io, QSPI_WRITE_COLOR | (LCD_CMD_RAMWR << 8),
                                             pixels, bytes));
}

static void send_strip_bus(const sgl_area_t *area, sgl_color_t *pixels, size_t count, bool rgb888)
{
    const uint32_t t_wait0 = now_us();

    /* The renderer and SPI DMA can work on different strips. Only the UI
     * task changes SGL's ready flags, after the previous DMA has retired.
     */
    wait_dma();
#ifdef SGL_PLAYER_DIAG_LYRIC_CLOCK_40MHZ
    if (first_strip) {
        const int view = app_view_kind();
        select_panel_clock((view == V_NP && M.ly) ||
                           (view == V_HOME && app_render_interactive()));
    }
#endif
    const uint32_t t_te = now_us();
    if (first_strip && te_edge != NULL) {
        if (app_frame_vsync()) {
            /* 局部高对比刷新（横向专辑滑条/歌词/播放指示）耗时远小于一帧 16.6 ms：
             * 先清掉旧挂起沿，再严格等下一次真实 TE 上升沿，保证所有条带赶在扫描线前写入 GRAM，彻底消除撕裂。 */
            (void)xSemaphoreTake(te_edge, 0);
            (void)xSemaphoreTake(te_edge, pdMS_TO_TICKS(20));
        } else if (xSemaphoreTake(te_edge, 0) != pdTRUE) {
            /* 有挂起的 TE 沿就直接拿它当同步点，没有才短等下一次。 */
            xSemaphoreTake(te_edge, pdMS_TO_TICKS(interactive ? 2 : 18));
        }
    }
    first_strip = false;
    const uint32_t t_sent = now_us();

    perf_acc.wait_us += t_te - t_wait0;
    perf_acc.te_wait_us += t_sent - t_te;
    perf_acc.strips += 1U;
    const size_t bytes = count * (rgb888 ? 3U : sizeof(sgl_color_t));
    perf_acc.bytes += (uint32_t)bytes;

    set_panel_rgb888(rgb888);
    if (rgb888) {
        write_rgb888_strip(area, pixels, bytes);
    } else {
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1,
                                                 area->x2 + 1, area->y2 + 1, pixels));
    }
    pending = true;
}

static void flush_strip(sgl_area_t *area, sgl_color_t *pixels)
{
    const size_t count = (size_t)(area->x2 - area->x1 + 1) * (size_t)(area->y2 - area->y1 + 1);

    const bool rgb888 = ui_rgb888_active(&sgl_system.fbdev.surf);
    /* 横向滑动/翻页动画输出本身已是总线字节序：直接跳过字节翻转、缓存写回和
     * 滚动条合成，避免每帧白写 ~750 KB PSRAM，恢复接近 60 FPS 的纯 DMA 速度。 */
    if (!rgb888 && !app_frame_bus_order()) {
        const uint32_t t_swap = now_us();
        swap_rgb565(pixels, count);
        perf_acc.swap_us += now_us() - t_swap;
        if (app_frame_needs_cache()) {
            cache_store_bus(area, pixels);
        }
        overlay_scrollbar_bus(area, pixels);
#ifdef SGL_PLAYER_LOCAL_BACKEND
        app_overlay_music_controls(area, pixels);
#endif
    } else if (rgb888) {
        overlay_scrollbar_rgb888(area, (uint8_t *)pixels);
    }
    send_strip_bus(area, pixels, count, rgb888);
}

/* 仅把偶数对齐的视口区域从总线序 ring 搬到 DMA 条带发出：
 * 零字节翻转、不重传静止顶栏/底栏，且双缓冲与 QSPI DMA 重叠。 */
void panel_view_blit(void)
{
    if (!panel_view_ready()) {
        return;
    }
    const size_t row_bytes = (size_t)SCR_W * sizeof(sgl_color_t);
    const int y_start = ring_top & ~1;
    int y_end = (ring_top + ring_h + 1) & ~1;
    if (y_end > SCR_H) y_end = SCR_H;

    for (int y0 = y_start; y0 < y_end; y0 += STRIP_ROWS) {
        const int rows = (y_end - y0 < STRIP_ROWS) ? (y_end - y0) : STRIP_ROWS;
        sgl_color_t *dst = buffers[blit_index & 1].pixels;

        blit_index ^= 1;
        for (int r = 0; r < rows; ++r) {
            memcpy(dst + (size_t)r * SCR_W, ring_row_any(y0 + r), row_bytes);
        }
        sgl_area_t area = {0, (int16_t)y0, SCR_W - 1, (int16_t)(y0 + rows - 1)};
        overlay_scrollbar_bus(&area, dst);
#ifdef SGL_PLAYER_LOCAL_BACKEND
        app_overlay_music_controls(&area, dst);
#endif
        send_strip_bus(&area, dst, (size_t)rows * SCR_W, false);
    }
}

bool panel_band_ready(void) { return ring != NULL; }

void panel_band_store_rows(int y0, int rows, sgl_color_t *src_native)
{
    if (ring == NULL || rows <= 0) {
        return;
    }
    panel_lyric_backdrop_invalidate();
    panel_home_backdrop_invalidate();
    const uint32_t t_swap = now_us();
    swap_rgb565(src_native, (size_t)rows * SCR_W);
    perf_acc.swap_us += now_us() - t_swap;

    const size_t row_bytes = (size_t)SCR_W * sizeof(sgl_color_t);
    for (int r = 0; r < rows; ++r) {
        const int y = y0 + r;
        if (y >= 0 && y < SCR_H) {
            memcpy(ring + (size_t)y * SCR_W, src_native + (size_t)r * SCR_W, row_bytes);
        }
    }
}

void panel_band_blit(int y1, int y2)
{
    if (ring == NULL) {
        return;
    }
    int y_start = y1 & ~1;
    int y_end = (y2 + 2) & ~1;
    if (y_start < 0) y_start = 0;
    if (y_end > SCR_H) y_end = SCR_H;
    if (y_end <= y_start) {
        return;
    }

    const size_t row_bytes = (size_t)SCR_W * sizeof(sgl_color_t);
    for (int y0 = y_start; y0 < y_end; y0 += STRIP_ROWS) {
        const int rows = (y_end - y0 < STRIP_ROWS) ? (y_end - y0) : STRIP_ROWS;
        sgl_color_t *dst = buffers[blit_index & 1].pixels;

        blit_index ^= 1;
        memcpy(dst, ring + (size_t)y0 * SCR_W, (size_t)rows * row_bytes);
        sgl_area_t area = {0, (int16_t)y0, SCR_W - 1, (int16_t)(y0 + rows - 1)};
        overlay_scrollbar_bus(&area, dst);
        send_strip_bus(&area, dst, (size_t)rows * SCR_W, false);
    }
}

esp_err_t panel_init(void)
{
    dma_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(dma_done != NULL, ESP_ERR_NO_MEM, TAG, "allocate DMA semaphore");

    const int vci_enable = player_board.lcd_vci_enable;
    if (vci_enable >= 0) {
        const gpio_config_t vci = {
            .pin_bit_mask = UINT64_C(1) << (unsigned)vci_enable,
            .mode = GPIO_MODE_OUTPUT,
        };
        ESP_RETURN_ON_ERROR(gpio_set_level(vci_enable, 0), TAG, "set AMOLED supply idle level");
        ESP_RETURN_ON_ERROR(gpio_config(&vci), TAG, "configure AMOLED supply enable");
        vTaskDelay(pdMS_TO_TICKS(10));
        ESP_RETURN_ON_ERROR(gpio_set_level(vci_enable, 1), TAG, "enable AMOLED supply");
        vTaskDelay(pdMS_TO_TICKS(120));
        ESP_LOGI(TAG, "AMOLED supply enabled on GPIO%d", vci_enable);
    }

    const spi_bus_config_t bus = {
        .sclk_io_num = player_board.lcd_clk,
        .data0_io_num = player_board.lcd_data[0],
        .data1_io_num = player_board.lcd_data[1],
        .data2_io_num = player_board.lcd_data[2],
        .data3_io_num = player_board.lcd_data[3],
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = sizeof(buffers[0].pixels),
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO),
                        TAG, "init QSPI");
    const esp_lcd_panel_io_spi_config_t io_config = {
        .cs_gpio_num = player_board.lcd_cs,
        .dc_gpio_num = -1,
        .pclk_hz = LCD_CLOCK_MHZ * 1000 * 1000,
        .trans_queue_depth = 1,
        .on_color_trans_done = color_done,
        .user_ctx = dma_done,
        .lcd_cmd_bits = 32,
        .lcd_param_bits = 8,
        .flags.quad_mode = 1,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io), TAG, "init panel IO");

    const co5300_vendor_config_t vendor = {
        .init_cmds = init_commands,
        .init_cmds_size = SGL_ARRAY_SIZE(init_commands),
        .flags.use_qspi_interface = 1,
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = player_board.lcd_reset,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = (void *)&vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_co5300(panel_io, &panel_config, &panel), TAG, "create CO5300");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel), TAG, "reset CO5300");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "init CO5300");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(panel, X_GAP, 0), TAG, "set CO5300 window");

    const int te_gpio = player_board.lcd_te;
    if (te_gpio >= 0) {
        const gpio_config_t te = {
            .pin_bit_mask = UINT64_C(1) << (unsigned)te_gpio,
            .mode = GPIO_MODE_INPUT,
            .intr_type = GPIO_INTR_POSEDGE,
        };
        te_edge = xSemaphoreCreateBinary();
        ESP_RETURN_ON_FALSE(te_edge != NULL, ESP_ERR_NO_MEM, TAG, "allocate TE semaphore");
        ESP_RETURN_ON_ERROR(gpio_config(&te), TAG, "configure TE");
        ESP_RETURN_ON_ERROR(gpio_install_isr_service(0), TAG, "install GPIO ISR");
        ESP_RETURN_ON_ERROR(gpio_isr_handler_add(te_gpio, vsync, te_edge), TAG, "register TE ISR");
    }

    sgl_fbinfo_t fb_info = {
        .xres = SCR_W,
        .yres = SCR_H,
        .buffer[0] = buffers[0].pixels,
        .buffer[1] = buffers[1].pixels,
        .buffer_size = SGL_ARRAY_SIZE(buffers[0].pixels),
        .flush_area = flush_strip,
    };
    ESP_RETURN_ON_FALSE(sgl_fbdev_register(&fb_info) == 0, ESP_FAIL, TAG, "register SGL display");
    ESP_LOGI(TAG, "CO5300, QSPI %d MHz, two %d-row buffers (%u bytes)",
             LCD_CLOCK_MHZ, STRIP_ROWS, (unsigned)sizeof(buffers));
    (void)panel_view_alloc();
    return ESP_OK;
}

void panel_draw(void)
{
    sgl_surf_t *surf = &sgl_system.fbdev.surf;
    const bool rgb888 = app_frame_rgb888();
    const uint32_t capacity = surf->size;
    const bool full_backdrop = prefer_full_backdrop();
    if (full_backdrop != full_backdrop_requested) panel_configure_cache(full_backdrop);
    if (lyric_backdrop.rows != lyric_cache_rows) panel_lyric_backdrop_invalidate();
    volume_backdrop_written = 0;
    if (!app_volume_visible()) volume_backdrop_ready = false;
    if (rgb888) surf->size = sizeof(buffers[0].pixels) / 3U;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    display_ppa_frame(rgb888 ? surf : NULL, sizeof(buffers[0]));
#endif
    ui_rgb888_target(rgb888 ? surf : NULL);
    sgl_task_handler_sync();
#ifdef SGL_PLAYER_LOCAL_BACKEND
    display_ppa_frame(NULL, 0);
#endif
    ui_rgb888_target(NULL);
    surf->size = capacity;
    if (volume_backdrop_written != 0) {
        const size_t total = rgb888_area_bytes(&volume_value_area) + rgb888_area_bytes(&volume_bars_area);
        volume_backdrop_ready = volume_backdrop_written == total;
    }
}

void panel_finish_frame(void)
{
    wait_dma();
    first_strip = true;
    perf_last = perf_acc;
    perf_acc = (panel_perf_t){0};
}

void panel_perf_take(panel_perf_t *out)
{
    if (out == NULL) return;
    *out = perf_last;
}

void panel_set_interactive(bool active) { interactive = active; }

esp_err_t panel_set_brightness(int percent)
{
    if (!display_on) return ESP_OK;
    return esp_lcd_panel_co5300_set_brightness(panel, percent);
}

void panel_set_on(bool on)
{
    if (on == display_on) return;
    panel_finish_frame();

    const int te_gpio = player_board.lcd_te;
    const int vci_enable = player_board.lcd_vci_enable;
    const int reset_gpio = player_board.lcd_reset;

    if (!on) {
        panel_lyric_backdrop_invalidate();
        panel_home_backdrop_invalidate();
        set_panel_rgb888(false);
        if (te_gpio >= 0) {
            (void)gpio_intr_disable(te_gpio);
            if (te_edge != NULL) {
                while (xSemaphoreTake(te_edge, 0) == pdTRUE) {}
            }
        }
        esp_err_t error = esp_lcd_panel_disp_on_off(panel, false);
        if (error != ESP_OK) ESP_LOGW(TAG, "Display off: %s", esp_err_to_name(error));
        error = esp_lcd_panel_disp_sleep(panel, true);
        if (error != ESP_OK) ESP_LOGW(TAG, "Display sleep: %s", esp_err_to_name(error));
        if (vci_enable >= 0) {
            if (reset_gpio >= 0) (void)gpio_set_level(reset_gpio, 0);
            (void)gpio_set_level(vci_enable, 0);
        }
        display_on = false;
        return;
    }

    if (vci_enable >= 0) {
        (void)gpio_set_level(vci_enable, 1);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    esp_err_t error = esp_lcd_panel_disp_sleep(panel, false);
    if (error != ESP_OK) ESP_LOGW(TAG, "Display wake: %s", esp_err_to_name(error));
    if (te_gpio >= 0) {
        if (te_edge != NULL) {
            while (xSemaphoreTake(te_edge, 0) == pdTRUE) {}
        }
        (void)gpio_intr_enable(te_gpio);
    }
    first_strip = true;
    display_on = true;
}

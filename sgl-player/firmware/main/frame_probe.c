#include "frame_probe.h"

#include "app.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "panel.h"
#include "unicode_font.h"

#if SGL_FRAME_PROBE

enum {
    /* 一次汇总的帧数；按 40 fps 约 1.5 秒，串口开销可忽略。 */
    PROBE_WINDOW_FRAMES = 60,
};

static const char *TAG = "probe";

/* 微秒转“十分之一毫秒”，成对展开成 整数.一位小数。 */
#define MS10(us) ((unsigned)(us) / 10U), ((unsigned)(us) % 10U)

typedef struct {
    uint32_t frames;      /* 通过闸门的帧数（含未刷像素的空帧） */
    uint32_t painted;     /* 其中真的刷了像素的帧数 */
    uint32_t window_start_us;
    uint32_t app_sum_us, app_max_us;
    uint32_t sgl_sum_us, sgl_max_us;
    uint32_t drain_sum_us, drain_max_us;
    uint32_t period_sum_us, period_max_us;
    /* 逐帧取到的面板统计之和（只对 painted 帧有意义） */
    uint32_t strips, bytes;
    uint32_t swap_us, wait_us, te_us;
    int view_last; /* 最近一帧的页面类型，用于区分“哪个页面在重画” */
} probe_window_t;

static probe_window_t win;

static uint32_t now_us(void) { return (uint32_t)esp_timer_get_time(); }

static uint32_t to_ms10(uint32_t us) { return (us + 50U) / 100U; }

void frame_probe_sample(uint32_t app_us, uint32_t sgl_us, uint32_t drain_us, uint32_t period_us)
{
    if (win.frames == 0U) win.window_start_us = now_us();
    win.frames++;
    win.app_sum_us += app_us;
    win.sgl_sum_us += sgl_us;
    win.drain_sum_us += drain_us;
    win.period_sum_us += period_us;
    if (app_us > win.app_max_us) win.app_max_us = app_us;
    if (sgl_us > win.sgl_max_us) win.sgl_max_us = sgl_us;
    if (drain_us > win.drain_max_us) win.drain_max_us = drain_us;
    if (period_us > win.period_max_us) win.period_max_us = period_us;

    panel_perf_t panel_stats = {0};
    panel_perf_take(&panel_stats);
    if (panel_stats.strips != 0U) {
        win.painted++;
        win.strips += panel_stats.strips;
        win.bytes += panel_stats.bytes;
        win.swap_us += panel_stats.swap_us;
        win.wait_us += panel_stats.wait_us;
        win.te_us += panel_stats.te_wait_us;
        win.view_last = app_view_kind();
    }
}

void frame_probe_tick(void)
{
    if (win.frames < PROBE_WINDOW_FRAMES) return;

    const uint32_t frames = win.frames;
    const uint32_t painted = win.painted ? win.painted : 1U;
    const uint32_t elapsed_us = now_us() - win.window_start_us;

    unicode_font_perf_t font_stats = {0};
    unicode_font_perf_take(&font_stats);

    const unsigned fps10 = elapsed_us
        ? (unsigned)((uint64_t)frames * 10000000ULL / elapsed_us) : 0U;
    const unsigned pfps10 = (elapsed_us && win.painted)
        ? (unsigned)((uint64_t)win.painted * 10000000ULL / elapsed_us) : 0U;

    const unsigned period_avg = to_ms10(win.period_sum_us / frames);
    const unsigned period_max = to_ms10(win.period_max_us);
    const unsigned app_avg = to_ms10(win.app_sum_us / frames);
    const unsigned app_max = to_ms10(win.app_max_us);
    const unsigned sgl_avg = to_ms10(win.sgl_sum_us / frames);
    const unsigned sgl_max = to_ms10(win.sgl_max_us);
    const unsigned drain_avg = to_ms10(win.drain_sum_us / frames);
    const unsigned drain_max = to_ms10(win.drain_max_us);
    const unsigned swap_avg = to_ms10(win.swap_us / painted);
    const unsigned wait_avg = to_ms10(win.wait_us / painted);
    const unsigned te_avg = to_ms10(win.te_us / painted);

    ESP_LOGI(TAG,
        "n=%u paint=%u fps=%u.%u pfps=%u.%u view=%d period=%u.%u/%u.%u "
        "app=%u.%u/%u.%u sgl=%u.%u/%u.%u drain=%u.%u/%u.%u "
        "strip=%u byte=%u swap=%u.%u wait=%u.%u te=%u.%u "
        "glyph hit=%u miss=%u page=%u raster=%u.%u",
        (unsigned)frames, (unsigned)win.painted,
        fps10 / 10U, fps10 % 10U, pfps10 / 10U, pfps10 % 10U, win.view_last,
        MS10(period_avg), MS10(period_max),
        MS10(app_avg), MS10(app_max),
        MS10(sgl_avg), MS10(sgl_max),
        MS10(drain_avg), MS10(drain_max),
        (unsigned)(win.strips / painted),
        (unsigned)(win.bytes / painted),
        MS10(swap_avg), MS10(wait_avg), MS10(te_avg),
        (unsigned)font_stats.hits,
        (unsigned)font_stats.misses,
        (unsigned)font_stats.page_loads,
        MS10(to_ms10(font_stats.raster_us)));

    win = (probe_window_t){0};
}

#endif

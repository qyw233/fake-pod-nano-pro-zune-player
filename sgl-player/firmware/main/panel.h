#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "sgl.h"

/* 一帧内 QSPI 刷新的实测开销，供 frame_probe 汇总。 */
typedef struct {
    uint32_t strips;      /* 本帧发出的条带数 */
    uint32_t bytes;       /* 本帧发出的像素字节数 */
    uint32_t swap_us;     /* 字节序翻转耗时合计 */
    uint32_t wait_us;     /* 等上一条 DMA 落地耗时合计 */
    uint32_t te_wait_us;  /* 等 TE 沿耗时 */
} panel_perf_t;

esp_err_t panel_init(void);
void panel_draw(void);
void panel_finish_frame(void);
void panel_set_interactive(bool interactive);
esp_err_t panel_set_brightness(int percent);
void panel_set_on(bool on);
bool panel_volume_backdrop_ready(void);
bool panel_volume_backdrop(sgl_surf_t *surf, sgl_area_t *area, bool restore);
void panel_lyric_backdrop(sgl_surf_t *surf, sgl_area_t *area, const sgl_pixmap_t *cover,
                          int track, int accent,
                          void (*paint)(sgl_surf_t *, sgl_area_t *, const sgl_pixmap_t *));
void panel_lyric_backdrop_invalidate(void);
bool panel_home_backdrop_ready(void);
void panel_home_backdrop(sgl_surf_t *surf, sgl_area_t *area, int asset_id,
                         void (*paint)(sgl_surf_t *, sgl_area_t *, int));
void panel_home_backdrop_invalidate(void);

/* 取上一完整帧的统计并清零累加器。 */
void panel_perf_take(panel_perf_t *out);

/* 视口缓存：单块整屏 PSRAM 缓冲（按 QSPI 总线字节序存放，不含滚动条）。
 * 整屏重画时按自然行序写入；提交后 [ring_top, ring_top + ring_h) 原地作为环形缓冲，
 * 滚动只改行偏移、在内部 SRAM 补画新露出条带并翻转写入环，再只把视口区域 DMA 发屏，
 * 省掉整屏 chrome 副本、panel_view_seed 拷贝、每帧整屏翻转及静止顶栏重传。 */
bool         panel_view_alloc(void);
bool         panel_view_ready(void);
bool         panel_view_matches(int top, int bottom);
void         panel_view_begin_full(void);
void         panel_view_commit(int top, int bottom);
void         panel_view_invalidate(void);
sgl_color_t *panel_scratch_buf(int *max_rows);
void         panel_view_store_rows(int y0, int rows, sgl_color_t *src_native);
void         panel_view_scroll(int dy);
void         panel_view_blit(void);                   /* 仅把视口区域发给面板 */
bool         panel_band_ready(void);
void         panel_band_store_rows(int y0, int rows, sgl_color_t *src_native);
void         panel_band_blit(int y1, int y2);         /* 离屏合成后锁 TE 纯 DMA 发出局部条带 */

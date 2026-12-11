#pragma once

#include <stdint.h>

/*
 * 帧率打点开关。
 *
 * 1 = 采集并把统计打到串口；0 = 全部编译期消失，行为与打点前完全一致。
 * 打点本身只读计时器与计数，不改变任何绘制、脏区或刷新决策。
 */
#ifndef SGL_FRAME_PROBE
#define SGL_FRAME_PROBE 1
#endif

#if SGL_FRAME_PROBE

/* 每画完一帧调用一次：
 * app_us   = app_refresh()（状态机 / 封面预热 / 脏区判定）
 * sgl_us   = sgl_task_handler_sync()（真正绘制 + 逐条 flush）
 * drain_us = panel_finish_frame()（等最后一笔 DMA 落地）
 * period_us = 与上一帧的间隔 */
void frame_probe_sample(uint32_t app_us, uint32_t sgl_us, uint32_t drain_us, uint32_t period_us);

/* 主循环每轮调用；窗口到期时打印一行汇总。 */
void frame_probe_tick(void);

#else

#define frame_probe_sample(app_us, sgl_us, drain_us, period_us) ((void)0)
#define frame_probe_tick() ((void)0)

#endif

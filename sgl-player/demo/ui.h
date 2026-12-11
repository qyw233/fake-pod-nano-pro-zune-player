/*
 * ui.h - drawing helpers for the 460x460 player.
 *
 * Text is placed the way CSS does it: the caller passes the top of the line box
 * and its height, ui_text() works out the baseline from the SGL font metrics.
 * Every primitive honours a global x offset, which is how the stack pushes and
 * pops pages (the incoming page slides in from the right).
 */
#ifndef UI_DRAW_H
#define UI_DRAW_H

#include <sgl.h>
#include <sgl_draw.h>
#include <sgl_font.h>

#include "assets.h"

#define SCR_W 460
#define SCR_H 460

/* palette (design stylesheet) */
#define C_WHITE   sgl_rgb(255, 255, 255)
#define C_GRAY    sgl_rgb(154, 154, 154)   /* .m   #9A9A9A */
#define C_STATUS  sgl_rgb(196, 196, 196)   /* .sb  #C4C4C4 */
#define C_SUB     sgl_rgb(208, 208, 208)   /* #D0D0D0 */
#define C_ROW     sgl_rgb(27, 27, 27)      /* .r.on #1B1B1B */
#define C_TRACK   sgl_rgb(68, 68, 68)      /* brightness track #444 */
#define C_BORDER  sgl_rgb(85, 85, 85)      /* .chip border #555 */
#define C_BOX     sgl_rgb(102, 102, 102)   /* .ck / .tg border #666 */
#define C_LYRIC1  sgl_rgb(168, 168, 168)   /* #A8A8A8 */
#define C_LYRIC2  sgl_rgb(208, 208, 208)   /* #D0D0D0 */

sgl_color_t ui_accent(void);

/* slide offset for page transitions */
void ui_set_offset(int dx);
int ui_offset(void);

/* clip everything to a rect (scroll viewports) */
void ui_clip(int x, int y, int w, int h);
void ui_clip_off(void);

/* font by pixel size (design uses 14..52); NULL when unsupported */
const sgl_font_t *ui_font(int size);

/* primitives ------------------------------------------------------------- */
void ui_fill(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
             sgl_color_t color);
void ui_fill_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                   sgl_color_t color, uint8_t alpha);
void ui_fill_rgb(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                 uint32_t rgb, uint8_t alpha);
/* Same blend, but with 4x4 ordered dithering so smooth ramps and large scrims
 * do not band in RGB565. Use for gradients; flat UI fills keep ui_fill_alpha. */
void ui_fill_alpha_dither(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                          sgl_color_t color, uint8_t alpha);
void ui_frame(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
              int width, sgl_color_t color);
void ui_segment(sgl_surf_t *surf, sgl_area_t *area, int x1, int y1, int x2, int y2,
                uint8_t width, sgl_color_t color);
void ui_ring(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
             int width, sgl_color_t color);
void ui_circle(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int radius,
               sgl_color_t color);
void ui_blit(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
             const sgl_pixmap_t *pixmap);
void ui_home_background(sgl_surf_t *surf, sgl_area_t *area, int asset_id);
/* fast single-pass RGB565 cover draw darkened to ~25% brightness (avoids extra alpha pass) */
void ui_blit_dim(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                 const sgl_pixmap_t *pixmap);
void ui_blit_alpha(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w, int h,
                   const sgl_pixmap_t *pixmap, uint8_t alpha);

/* text ------------------------------------------------------------------- */
void ui_text(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
             const sgl_font_t *font, sgl_color_t color, const char *str,
             float tracking);
void ui_text_baseline(sgl_surf_t *surf, sgl_area_t *area, int x, int baseline,
                      const sgl_font_t *font, sgl_color_t color, const char *str,
                      float tracking);
void ui_text_right(sgl_surf_t *surf, sgl_area_t *area, int right, int y_top,
                   int line_h, const sgl_font_t *font, sgl_color_t color,
                   const char *str, float tracking);
void ui_text_center(sgl_surf_t *surf, sgl_area_t *area, int cx, int y_top,
                    int line_h, const sgl_font_t *font, sgl_color_t color,
                    const char *str, float tracking);
/* clips to max_w and finishes with "..." when it does not fit */
void ui_text_clip(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
                  const sgl_font_t *font, sgl_color_t color, const char *str,
                  float tracking, int max_w);
/* draws text clipped strictly to [x, x + max_w) shifted left by scroll_x */
void ui_text_scroll(sgl_surf_t *surf, sgl_area_t *area, int x, int y_top, int line_h,
                    const sgl_font_t *font, sgl_color_t color, const char *str,
                    float tracking, int max_w, int scroll_x);
int  ui_text_width(const sgl_font_t *font, const char *str, float tracking);
/* Ink bounds relative to the pen and baseline, with zero tracking.
 * On a false result, use the whole text clip as the damage bounds. */
bool ui_text_ink(const sgl_font_t *font, const char *str, int width, bool ellipsis, sgl_area_t *ink);
int  ui_text_warm_step(const sgl_font_t *font, const char *str, int byte_offset, int budget);
int  ui_baseline(int y_top, int line_h, const sgl_font_t *font);

/* icons ------------------------------------------------------------------ */
void ui_icon_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                  sgl_color_t color);
void ui_icon_pause(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                   sgl_color_t color);
void ui_icon_skip(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                  bool backward, sgl_color_t color);
void ui_icon_bluetooth(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, bool crossed, sgl_color_t color);
void ui_icon_repeat(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, bool one, sgl_color_t color);
void ui_icon_shuffle(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size, sgl_color_t color);
void ui_icon_chevron(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                     int h, sgl_color_t color);
void ui_icon_chevron_right(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int w,
                           int h, sgl_color_t color);
void ui_icon_note(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                  sgl_color_t color);
void ui_icon_folder(sgl_surf_t *surf, sgl_area_t *area, int x, int y,
                    sgl_color_t color);
void ui_icon_file(sgl_surf_t *surf, sgl_area_t *area, int x, int y,
                  sgl_color_t color);
void ui_icon_speaker(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                     sgl_color_t color);
void ui_icon_list_play(sgl_surf_t *surf, sgl_area_t *area, int x, int y, int size,
                       sgl_color_t color);
void ui_icon_cross(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                   sgl_color_t color);
void ui_icon_plus(sgl_surf_t *surf, sgl_area_t *area, int cx, int cy, int size,
                  sgl_color_t color);
/* 4 little equalizer bars, animated while playing */
void ui_bars(sgl_surf_t *surf, sgl_area_t *area, int x, int bottom, uint32_t ms,
             bool playing, sgl_color_t color);

#endif /* UI_DRAW_H */

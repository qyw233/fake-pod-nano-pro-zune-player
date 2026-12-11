/*
 * app.h - view stack, gesture engine and the single SGL canvas.
 */
#ifndef APP_H
#define APP_H

#include <stdbool.h>
#include <stdint.h>

#include <sgl.h>

#ifdef __cplusplus
extern "C" {
#endif

/* views (each one is a full screen) */
enum {
    V_HOME = 0, V_MUSIC, V_ALBUM, V_ARTIST, V_NP, V_FILES, V_EQ, V_SETTINGS, V_PLAYBACK,
    V_BT, V_BT_SETTINGS, V_CORNER_SETTINGS, V_CORNER_LEARN, V_MUSIC_SEARCH,
    V_USB, V_USB_OPTIONS, V_USB_CONFIRM, V_USB_VOLUME, V_USB_MIC, V_USB_DRIVER, V_KIND_COUNT
};

enum { LYRIC_VIEW_TOP = 96, LYRIC_VIEW_BOTTOM = 420 };

/* actions a tap target can carry */
enum {
    A_NONE = 0,
    A_BACK, A_GO_NP, A_GO_MUSIC, A_GO_FILES, A_GO_SETTINGS, A_GO_EQ,
    A_TOAST_VIDEOS, A_TOAST_PICTURES, A_TOAST_RADIO,
    A_TAB, A_TRACK, A_PLAY_ALL, A_ALBUM, A_ARTIST,
    A_PP, A_NEXT, A_PREV, A_VOL, A_HUD_CLOSE,
    A_SHUF, A_SLEEP, A_BRIGHT, A_TONE, A_ACCENT, A_PRESET,
    A_FILE, A_FILE_LP, A_PLAY_SEL, A_ADD, A_DELETE,
    A_DLG_YES, A_DLG_NO, A_CTL_BACK, A_LYR_CLOSE, A_DISMISS, A_DEVICE_SETTINGS,
    A_NAS_LIBRARY, A_MORE_APPS, A_KEY_MODE,
    A_GO_BT, A_BT_RECEIVE, A_BT_SEND, A_BT_STOP, A_BT_PEER, A_BT_REMOTE, A_BT_SCAN,
    A_GO_BT_SETTINGS, A_REPEAT,
    A_GO_CORNER_SETTINGS, A_CORNER_TOGGLE, A_CORNER_LEARN,
    A_GO_CURRENT_MUSIC, A_MUSIC_FOLDER,
    A_CORNER_RESIZE, A_LETTER_INDEX, A_GO_MUSIC_SEARCH, A_SEARCH_KEY, A_SEARCH_KEYPAD,
    A_GO_PLAYBACK, A_PB_GAIN, A_PB_AMP, A_PB_FILTER, A_PB_HPF, A_PB_BAL_RESET,
    A_PB_CURVE, A_PB_RAMP, A_PB_AMUTE, A_PB_RESET,
    A_GO_USB, A_USB_OPTIONS, A_USB_MODE, A_USB_HOLD_HINT, A_USB_HOLD, A_USB_READ_ONLY, A_USB_HOST_VOLUME,
    A_USB_RESCAN, A_USB_PLUG_MODE, A_USB_VOLUME, A_USB_MIC, A_USB_DRIVER,
};

/* slider ids */
enum { SL_PG = 0, SL_VOL, SL_BR, SL_BAL, SL_VOL_MAX, SL_VOL_MIN, SL_USB_VOL, SL_EQ0 };
enum { FILE_ROW_HEIGHT = 74 };

sgl_obj_t *app_init(void);

/* 滚动条的位置（pages.c 与面板合成共用同一组常量）。
 * 它在屏幕上是固定的，不随列表内容滚动；为了让它不被视口平移拖着走，
 * 改为由面板在条带落地前统一合成，画家不再把它画进缓存。 */
enum { UI_SBAR_X = 455, UI_SBAR_W = 3 };
bool app_scrollbar_owned(void);
bool app_scrollbar_rect(int *x, int *y, int *w, int *h, sgl_color_t *color);
#ifdef SGL_PLAYER_LOCAL_BACKEND
void app_overlay_music_controls(const sgl_area_t *area, sgl_color_t *pixels);
int app_music_index_scroll(int tab, int top, int bottom, int content);
void pg_music_search(sgl_surf_t *s, sgl_area_t *a, bool keypad);
void app_set_usb_root(void);
unsigned app_usb_hold_progress(void);
void pg_usb(sgl_surf_t *s, sgl_area_t *a);
void pg_usb_options(sgl_surf_t *s, sgl_area_t *a);
void pg_usb_confirm(sgl_surf_t *s, sgl_area_t *a, int target);
void pg_usb_volume(sgl_surf_t *s, sgl_area_t *a);
void pg_usb_mic(sgl_surf_t *s, sgl_area_t *a);
void pg_usb_driver(sgl_surf_t *s, sgl_area_t *a);
#endif

/* input: the same four calls on PC (mouse) and on the ESP32 (touch panel) */
void app_input_down(int x, int y);
void app_input_move(int x, int y);
void app_input_up(int x, int y);
void app_input_cancel(void);
void app_input_wheel(int dy);
void app_show_volume(void);
void app_screen_off_corner(int corner);
void app_key(int key);                  /* debug shortcuts only */

void     app_tick(uint32_t dt_ms);
/* 返回本帧实际走了哪条刷新路径，供 main 决定要不要跑 SGL 的绘制任务。 */
enum {
    APP_FRAME_NONE = 0,     /* 什么都没画 */
    APP_FRAME_FULL = 1,     /* 整屏重画（SGL 负责） */
    APP_FRAME_PARTIAL = 2,  /* 只补了局部脏区（进度条等） */
    APP_FRAME_SHIFTED = 3,  /* 滚动：平移缓存 + 只补新露出的一条，已自行搬运 */
};
int      app_refresh(void);
/* 一帧彻底落地后调用，用来记录“屏幕上这份画面”对应的滚动位置。 */
void     app_frame_committed(void);
void     app_force_full(void);
void     app_set_boot_screen(bool shown);
bool     app_render_interactive(void);
bool     app_lyric_animating(void);
bool     app_frame_needs_cache(void);
bool     app_frame_vsync(void);
bool     app_frame_bus_order(void);
bool     app_frame_rgb888(void);
bool     app_volume_visible(void);
bool     app_collecting_hits(void);
bool     app_load_thumbnails(void);
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
const uint8_t *app_album_grid_detail(int album, int x, int y, int top);
#endif
uint32_t app_asset_bytes(void);
int      app_brightness(void);          /* 30..100, applied at flush */
int      app_playhead_position_ms(void);
int      app_lyric_position_ms(void);
bool     app_lyric_anim(int *from_idx, int *to_idx, int *ease_q10);
int      app_lyric_scroll_x(const char *str, const sgl_font_t *font, int max_w,
                            int start_ms, int end_ms);
void     app_lyric_scroll_cached(int *pri_x, int *trans_x);

/* debug / tooling -------------------------------------------------------- */
void        app_debug_state(int which); /* reproduce one reference page */
int         app_view_kind(void);
int         app_stack_depth(void);
int         app_ui_flags(void);         /* bit0 controls, bit1 lyrics, bit2 hud, bit3 dialog */
int         app_view_scroll(void);

/* services the page painters use ---------------------------------------- */
bool     app_clock(int *hh, int *mm);
uint32_t app_anim_ms(void);
int      app_scroll(void);
int      app_scroll_clamp(int top, int bottom, int content);
int      app_hscroll_clamp(int top, int bottom, int content);
void     app_note_bars(int top, int bottom);
int      app_scroll_rows(int top, int bottom, int content, int row_height, int prefix);
bool     app_pressed_is(int act, intptr_t a1);

/* hit registration (called by pages.c while painting) */
void hit_add(int act, intptr_t a1, intptr_t a2, int x, int y, int w, int h);
void hit_lp(int act);        /* marks the most recent hit with a long-press action */
void slider_add(int id, int x, int y, int w, int h, int inverted);
/* while a scroll list is painted, taps outside its viewport must not hit rows
 * that are scrolled off screen (the DOM clips them, a rect list does not) */
void hit_clip_set(int top, int bottom);

/* pages ------------------------------------------------------------------ */
void pg_home(sgl_surf_t *s, sgl_area_t *a);
bool pg_home_damage(int old_scroll, int new_scroll, int old_press, int new_press, bool bars_visible);
void pg_home_sync_hits(int scroll, int *bars_top, int *bars_bot);
void pg_music(sgl_surf_t *s, sgl_area_t *a, int tab, int group);
void pg_album(sgl_surf_t *s, sgl_area_t *a, int album);
void pg_artist(sgl_surf_t *s, sgl_area_t *a, int artist);
void pg_np(sgl_surf_t *s, sgl_area_t *a);
bool pg_lyric_damage(bool full);
void pg_bluetooth(sgl_surf_t *s, sgl_area_t *a);
void pg_bluetooth_settings(sgl_surf_t *s, sgl_area_t *a);
void pg_files(sgl_surf_t *s, sgl_area_t *a);
void pg_eq(sgl_surf_t *s, sgl_area_t *a);
void pg_settings(sgl_surf_t *s, sgl_area_t *a);
void pg_playback(sgl_surf_t *s, sgl_area_t *a);
void pg_corner_settings(sgl_surf_t *s, sgl_area_t *a);
void pg_corner_learn(sgl_surf_t *s, sgl_area_t *a, bool learning);
bool app_corner_learning(void);
int  app_corner_preview_radius(int corner);
bool app_corner_resizing(void);
void pg_volume(sgl_surf_t *s, sgl_area_t *a);
void pg_volume_controls(sgl_surf_t *s, sgl_area_t *a);
extern const sgl_area_t volume_value_area;
extern const sgl_area_t volume_bars_area;
enum { VOLUME_BAR_X = 372, VOLUME_BAR_Y = 73, VOLUME_BAR_W = 56,
       VOLUME_BAR_H = 13, VOLUME_BAR_PITCH = 17 };
void pg_dialog(sgl_surf_t *s, sgl_area_t *a, int items);
void pg_toast(sgl_surf_t *s, sgl_area_t *a, const char *text);

#ifdef __cplusplus
}
#endif

#endif /* APP_H */


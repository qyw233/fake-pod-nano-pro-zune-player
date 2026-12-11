/*
 * app.c - one SGL canvas, a stack of full-screen views and a touch gesture
 * engine (tap, long press, drag, swipe, scroll with inertia).
 *
 * The navigation model is the one from the design: push() slides a page in,
 * back() pops it, and "now playing" is a real page in that stack (to_np() pops
 * back to it instead of pushing a second copy).  Pages register their tap
 * targets while they paint, exactly like the DOM does with data- attributes.
 */
#include "app.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "assets.h"
#include "model.h"
#include "ui.h"
#include "ui_rgb888.h"

#if defined(ESP_PLATFORM)
#include "panel.h"   /* 视口缓存：滚动时只补新露出的一条 */
#ifdef SGL_PLAYER_LOCAL_BACKEND
#include "display_accel.h"
#endif
#endif

#if defined(SGL_PLAYER_LOCAL_BACKEND)
#include "bluetooth_audio.h"
#include "esp_heap_caps.h"
#include "local_player.h"
#include "music_index.h"
#include "music_ui_fonts.h"
#include "usb_mode.h"
#elif defined(SGL_PLAYER_LIVE_BACKEND)
#include "sgl_frontend.h"
#endif

#define MAX_HITS    48  /* one page's visible rows, header and controls */
#define MAX_SLIDERS 10
#define MAX_VIEWS   10

typedef struct {
    uint8_t kind;
    int     arg;
    char    name[24];
    int     scroll;
    int     content;
    int     sc_top, sc_bottom;
    int     hscroll;
    int     hcontent;
    int     h_top, h_bot;
    int     bars_top, bars_bot;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    int     music_group;
    int     focus_row;
    bool    locate_current;
#endif
} view_t;

typedef struct {
    int      act;
    int      lp_act;
    intptr_t a1, a2;
    int16_t  x, y, w, h;
} hit_t;

typedef struct {
    int     id;
    int16_t x, y, w, h;
    uint8_t inv;
} slider_t;

static sgl_obj_t *s_canvas;
static view_t     s_st[MAX_VIEWS];
static int        s_sn = 1;
static view_t    *s_painting;

static hit_t      s_hits[MAX_HITS];
static int        s_nhits;
static slider_t   s_sl[MAX_SLIDERS];
static int        s_nsl;
static bool       s_reg;
static int        s_hit_top, s_hit_bot = 460;

static int        s_p_act;
static intptr_t   s_p_a1;

static uint32_t   s_now;
#ifdef SGL_PLAYER_LOCAL_BACKEND
static uint32_t   s_thumb_idle_at;
static bool       s_thumb_ready;
static uint32_t   s_seen_thumb_rev;
#if defined(ESP_PLATFORM)
static struct {
    struct {
        int album;
        sgl_area_t area;
    } visible[8];
    unsigned count, next;
    uint32_t generation, full_at;
    local_album_detail_t frame;
} s_album_grid;
#endif
static int        s_music_letter = -1;
static uint32_t   s_letter_dirty;
static uint32_t   s_letter_until;
static bool       s_letter_bubble_dirty;
static bool       s_search_keypad;

static bool receiving_audio(void)
{
    bt_audio_info_t bt;
    bt_audio_info(&bt);
    return bt.mode == BT_AUDIO_RECEIVE &&
        (bt.state == BT_AUDIO_CONNECTED || bt.state == BT_AUDIO_STREAMING);
}
#endif
static bool       s_dirty = true;
static bool       s_hscroll_dirty;
static bool       s_hscroll_frame;
static bool       s_boot_screen;
static bool       s_fixed_clock;
static int        s_last_sec = -1;
static int        s_last_lyric = -1;
static int        s_seek_preview_ms = -1;
static uint32_t   s_bars_at;

enum { LYRIC_ANIM_MS = 320 };

static struct {
    bool     active;
    bool     was_open;
    int      last_track;
    int      last_count;
    int      from;
    int      to;
    uint32_t t0;
    int      last_scroll_p;
    int      last_scroll_t;
    int      smooth_base_ms;
    uint32_t smooth_at;
    int      warm_cur;
    int      warm_stage;
    int      warm_off;
} s_lyr;

static struct {
    int    kind;        /* 0 none, 1 push, 2 pop */
    uint32_t t0;
    view_t popped;
} s_anim;

static struct {
    bool     active, modal;
    int      x0, y0, x, y;
    int      axis;      /* 0 undecided, 1 horizontal, 2 vertical */
    bool     moved, consumed, lp_done, vg, caught_inertia;
    int      hit, sl, lp_hit;
    int      vol0;
    int      scroll0;
    int      hscroll0;
    bool     scrollable, hscrollable, hscrolled;
    uint32_t t0, lt;
    float    vscroll;
    float    vhscroll;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    corner_id_t corner;
    int corner_radius, corner_preview;
    bool letter_rail;
#endif
} s_g;

static bool     s_hud, s_dlg;
static bool     s_home_press_dirty, s_home_scroll_ready, s_home_scroll_frame, s_seek_dirty;
static bool     s_home_shown_playing;
static int      s_home_shown_scroll, s_home_shown_press;
static bool     s_volume_dirty, s_volume_partial;
static int      s_volume_shown;
static int      s_dlg_items;
static uint32_t s_hud_t0, s_ctl_t0;
static char     s_toast[48];
static bool     s_toast_on;
static uint32_t s_toast_t0;

static float    s_inertia;
static float    s_scroll_remainder;
static bool     s_inertia_on;
static float    s_hinertia;
static float    s_hscroll_remainder;
static bool     s_hinertia_on;

#ifdef SGL_PLAYER_LOCAL_BACKEND
enum { SLIDE_PAGE = 190, SLIDE_SETTLE = 115, SLIDE_TAB = 3 };
static struct {
    sgl_color_t *pixels;
    const sgl_color_t *frame[2];
    bool captured;
    bool held;
    bool commit;
    int direction;
    int offset;
    view_t target_music;
} s_slide;
static struct {
    sgl_color_t *pixels;
    int tab, group, scroll, focus_row, resolved_scroll, track, accent, volume, songs;
    uint32_t artwork, used;
    bool playing, valid;
} s_music_frames[3];
static uint32_t s_music_frame_use;
static uint32_t s_next_warm_time;

static void release_slide(void)
{
    heap_caps_free(s_slide.pixels);
    memset(&s_slide, 0, sizeof(s_slide));
}
#endif

/* ---------------------------------------------------------------- helpers */
/* 滚动平移快路径的状态。只有滚动事件产生的脏帧才允许走平移：任何其它
 * mark_dirty 都会把 s_shift_ok 关掉，这一帧退化成整屏重画，行为不变。 */
static bool        s_shift_ok = true;
static bool        s_shift_valid;
static bool        s_shift_painting;   /* 正在往视口缓存里补画一条 */
static int         s_shift_scroll;
static int         s_shift_depth;
static const void *s_shift_view;
static int         s_last_frame_mode = APP_FRAME_FULL;

/* 仅部分页面在绘制时检查 app_pressed_is()（列表页无按压态高亮）。
 * 跳过无按压视觉反馈的按/移重画，可避免每次划列表起手多出 1~2 次 40 ms 整屏重画。 */
static bool action_has_press_visual(int kind, int act)
{
    if (act == A_NONE) return false;
    return kind == V_HOME || kind == V_BT || kind == V_BT_SETTINGS || kind == V_CORNER_LEARN;
}

static void mark_dirty(void) { s_dirty = true; s_shift_ok = false; }
/* 纯滚动：本轮仍然只动了滚动位置。 */
static void mark_dirty_scroll(void) { s_dirty = true; }
/* 横向专辑条局部滚动：只重画 h_top..h_bot 条带，不触发整屏重画与视口缓存写回。 */
static void mark_dirty_hscroll(void)
{
    s_hscroll_dirty = true;
    s_shift_valid = false;
#if defined(ESP_PLATFORM)
    panel_view_invalidate();
#endif
}

static void toast(const char *text)
{
    snprintf(s_toast, sizeof(s_toast), "%s", text);
    s_toast_on = true;
    s_toast_t0 = s_now;
    mark_dirty();
}

/* --------------------------------------------------------------- the stack */
static view_t *top_view(void) { return &s_st[s_sn - 1]; }
static bool view_scrollbar_rect(const view_t *v, int *x, int *y, int *w, int *h, sgl_color_t *color);

static void redraw_press(int action)
{
    const view_t *view = top_view();
    if (!action_has_press_visual(view->kind, action)) return;
    if (view->kind != V_HOME) {
        mark_dirty();
        return;
    }
    if (s_g.modal || action == A_VOL || (unsigned)s_g.hit >= (unsigned)s_nhits) return;
    const hit_t *hit = &s_hits[s_g.hit];
    if (hit->act != action) return;
    sgl_area_t row = {0, hit->y, SCR_W - 1, hit->y + hit->h - 1};
    sgl_dirty_area_push(&row);
    s_home_press_dirty = true;
}

static void sync_home_hits(void)
{
    view_t *v = top_view();
    if (v->kind != V_HOME || s_anim.kind || s_boot_screen || s_hud || s_dlg) return;
    int keep = 0;
    for (int i = 0; i < s_nhits; i++) {
        if (s_hits[i].y < 34) s_hits[keep++] = s_hits[i];
    }
    s_nhits = keep;
    s_nsl = 0;
    s_reg = true;
    pg_home_sync_hits(v->scroll, &v->bars_top, &v->bars_bot);
    s_reg = false;
}

static void push_kind(int kind, int arg, const char *name)
{
    view_t *v;

    if (s_anim.kind) return;
    if (s_sn >= MAX_VIEWS) {
        memmove(&s_st[0], &s_st[1], sizeof(view_t) * (size_t)(s_sn - 1));
        s_sn--;
    }
    v = &s_st[s_sn++];
    memset(v, 0, sizeof(*v));
    v->kind = (uint8_t)kind;
    v->arg = arg;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    v->focus_row = -1;
    v->music_group = -1;
#endif
    if (name != NULL) snprintf(v->name, sizeof(v->name), "%s", name);
    s_anim.kind = 1;
    s_anim.t0 = s_now;
    mark_dirty();
}

static void pop_page(void)
{
    if (s_anim.kind || s_sn <= 1) return;
    s_anim.popped = s_st[s_sn - 1];
    s_anim.kind = 2;
    s_anim.t0 = s_now;
    mark_dirty();
}

static void pop_now(void)
{
    if (s_sn <= 1) return;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (top_view()->kind == V_MUSIC_SEARCH) music_search_clear();
#endif
    s_sn--;
}

static void go_np(void)
{
    for (int i = 0; i < s_sn; i++) {
        if (s_st[i].kind != V_NP) continue;
        while (s_sn - 1 > i) pop_now();
        s_anim.kind = 0;
#ifdef SGL_PLAYER_LOCAL_BACKEND
        release_slide();
#endif
        mark_dirty();
        return;
    }
    push_kind(V_NP, 0, NULL);
}

static void back(void)
{
    view_t *v = top_view();

    if (s_anim.kind) return;
    if (v->kind == V_NP) {
        if (M.ly) { M.ly = false; mark_dirty(); return; }
    }
    if (v->kind == V_FILES) {
        if (M.sel_mode) { fs_clear_select(); mark_dirty(); return; }
        if (M.path_n > 0) { fs_up(); v->scroll = 0; mark_dirty(); return; }
    }
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (v->kind == V_BT) {
        bt_audio_info_t bt;
        bt_audio_info(&bt);
        if (bt.mode != BT_AUDIO_SEND ||
            (bt.state != BT_AUDIO_CONNECTED && bt.state != BT_AUDIO_STREAMING)) {
            local_select_bluetooth(BT_AUDIO_OFF);
        }
    }
#endif
    pop_page();
}

/* --------------------------------------------------------------- hit tests */
void hit_add(int act, intptr_t a1, intptr_t a2, int x, int y, int w, int h)
{
    hit_t *t;
    int y0 = y, y1 = y + h;

    if (!s_reg || act == A_NONE || s_nhits >= MAX_HITS) return;
    if (y0 < s_hit_top) y0 = s_hit_top;
    if (y1 > s_hit_bot) y1 = s_hit_bot;
    if (y1 <= y0) return;
    t = &s_hits[s_nhits++];
    t->act = act;
    t->lp_act = A_NONE;
    t->a1 = a1;
    t->a2 = a2;
    t->x = (int16_t)x;
    t->y = (int16_t)y0;
    t->w = (int16_t)w;
    t->h = (int16_t)(y1 - y0);
}

void hit_clip_set(int top, int bottom)
{
    s_hit_top = top;
    s_hit_bot = bottom;
}

void hit_lp(int act)
{
    if (!s_reg || s_nhits == 0) return;
    s_hits[s_nhits - 1].lp_act = act;
}

void slider_add(int id, int x, int y, int w, int h, int inverted)
{
    slider_t *s;
    int y0 = y, y1 = y + h;

    if (!s_reg || s_nsl >= MAX_SLIDERS) return;
    if (!inverted) {
        if (y0 < s_hit_top) y0 = s_hit_top;
        if (y1 > s_hit_bot) y1 = s_hit_bot;
        if (y1 <= y0) return;
    }
    s = &s_sl[s_nsl++];
    s->id = id;
    s->x = (int16_t)x;
    s->y = (int16_t)y0;
    s->w = (int16_t)w;
    s->h = (int16_t)(y1 - y0);
    s->inv = (uint8_t)inverted;
}

static bool inside(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static int find_hit(int x, int y)
{
    for (int i = s_nhits - 1; i >= 0; i--)
        if (inside(x, y, s_hits[i].x, s_hits[i].y, s_hits[i].w, s_hits[i].h)) return i;
    return -1;
}

static int find_slider(int x, int y)
{
    for (int i = s_nsl - 1; i >= 0; i--)
        if (inside(x, y, s_sl[i].x, s_sl[i].y, s_sl[i].w, s_sl[i].h)) return i;
    return -1;
}

static int find_lp(int x, int y)
{
    for (int i = s_nhits - 1; i >= 0; i--) {
        if (s_hits[i].lp_act == A_NONE) continue;
        if (inside(x, y, s_hits[i].x, s_hits[i].y, s_hits[i].w, s_hits[i].h)) return i;
    }
    return -1;
}

bool app_pressed_is(int act, intptr_t a1)
{
    return s_p_act == act && s_p_a1 == a1;
}

/* -------------------------------------------------------------- scroll API */
int app_scroll(void) { return s_painting != NULL ? s_painting->scroll : 0; }

int app_scroll_clamp(int top, int bottom, int content)
{
    view_t *v = s_painting;
    int max;

    if (v == NULL) return 0;
    v->sc_top = top;
    v->sc_bottom = bottom;
    v->content = content;
    max = content - (bottom - top);
    if (max < 0) max = 0;
    if (v->scroll > max) v->scroll = max;
    if (v->scroll < 0) v->scroll = 0;
    return v->scroll;
}

int app_hscroll_clamp(int top, int bottom, int content)
{
    view_t *v = s_painting;
    int max;

    if (v == NULL) return 0;
    v->h_top = top;
    v->h_bot = bottom;
    v->hcontent = content;
    max = content - SCR_W;
    if (max < 0) max = 0;
    if (v->hscroll > max) v->hscroll = max;
    if (v->hscroll < 0) v->hscroll = 0;
    return v->hscroll;
}

void app_note_bars(int top, int bottom)
{
    view_t *v = s_painting;
    if (v == NULL || bottom <= top) return;
    if (top < 0) top = 0;
    if (bottom > SCR_H) bottom = SCR_H;
    if (bottom <= top) return;
    if (v->bars_bot <= v->bars_top) {
        v->bars_top = top;
        v->bars_bot = bottom;
    } else {
        if (top < v->bars_top) v->bars_top = top;
        if (bottom > v->bars_bot) v->bars_bot = bottom;
    }
}

int app_scroll_rows(int top, int bottom, int content, int row_height, int prefix)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    view_t *view = s_painting;
    if (view && view->focus_row >= 0) {
        view->scroll = prefix + view->focus_row * row_height - (bottom - top - row_height) / 2;
        view->focus_row = -1;
    }
#else
    (void)row_height;
    (void)prefix;
#endif
    return app_scroll_clamp(top, bottom, content);
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
enum { MUSIC_TABS = PL_TRACKS_FOLDER + 1 };

static const music_index_groups_t *view_letter_groups(const view_t *view)
{
    if (view->kind != V_MUSIC || view->music_group >= 0) return NULL;
    return music_index_groups(view->arg);
}

int app_music_index_scroll(int tab, int top, int bottom, int content)
{
    view_t *view = s_painting;
    if (view && view->focus_row >= 0) {
        const int y = music_index_item_y(tab, view->focus_row);
        if (y >= 0) view->scroll = y - (bottom - top - MUSIC_INDEX_LIST_ROW_H) / 2;
        view->focus_row = -1;
    }
    return app_scroll_clamp(top, bottom, content);
}

static int letter_at_y(const music_index_groups_t *groups, int y)
{
    const unsigned slot = sgl_clamp((y - MUSIC_INDEX_RAIL_TOP) * MUSIC_INDEX_GROUPS / MUSIC_INDEX_RAIL_H,
                                    0, MUSIC_INDEX_GROUPS - 1);
    const uint32_t forward = groups->mask >> slot;
    return forward ? (int)(slot + __builtin_ctz(forward)) : 31 - __builtin_clz(groups->mask);
}

static void select_music_letter(int letter)
{
    if (s_music_letter == letter) return;
    if (s_music_letter >= 0) s_letter_dirty |= UINT32_C(1) << s_music_letter;
    if (letter >= 0) s_letter_dirty |= UINT32_C(1) << letter;
    s_music_letter = letter;
    s_letter_bubble_dirty = true;
}

enum {
    LETTER_BUBBLE_SIZE = 140,
    LETTER_BUBBLE_TIMEOUT = 700,
    LETTER_BUBBLE_X = (SCR_W - LETTER_BUBBLE_SIZE) / 2,
    LETTER_BUBBLE_Y = (SCR_H - LETTER_BUBBLE_SIZE) / 2,
    LETTER_RAIL_CENTER_X = (MUSIC_INDEX_RAIL_X + SCR_W) / 2,
    LETTER_RAIL_PAD = 2,
};

static int rail_letter_center(int letter)
{
    const int rows_h = MUSIC_INDEX_RAIL_H - 2 * LETTER_RAIL_PAD;
    return MUSIC_INDEX_RAIL_TOP + LETTER_RAIL_PAD +
           ((2 * letter + 1) * rows_h + MUSIC_INDEX_GROUPS) / (2 * MUSIC_INDEX_GROUPS);
}

static uint16_t output_pixel(uint16_t pixel, bool bus_order)
{
    return bus_order ? __builtin_bswap16(pixel) : pixel;
}

static void overlay_glyph(const sgl_area_t *area, sgl_color_t *pixels, bool bus_order,
                          uint32_t codepoint, int x, int cy, const sgl_font_t *font, sgl_color_t ink)
{
    const unsigned id = sgl_search_unicode_ch_index(font, codepoint);
    const sgl_font_table_t *glyph = &font->table[id];
    const int left = x + glyph->ofs_x;
    const int baseline = cy + (font->font_height + 1) / 2 - font->base_line;
    const int top = baseline - glyph->ofs_y - glyph->box_h;
    sgl_area_t clip = {left, top, left + glyph->box_w - 1, top + glyph->box_h - 1};
    sgl_area_t strip = *area;
    if (!sgl_area_selfclip(&clip, &strip)) return;
    const uint8_t *alpha = font->bitmap + glyph->bitmap_index;
    const int stride = area->x2 - area->x1 + 1;
    const uint16_t opaque = output_pixel(ink.full, bus_order);
    for (int y = clip.y1; y <= clip.y2; ++y) {
        int i = (y - top) * glyph->box_w + clip.x1 - left;
        sgl_color_t *dst = pixels + (y - area->y1) * stride + clip.x1 - area->x1;
        for (int x = clip.x1; x <= clip.x2; ++x, ++i, ++dst) {
            const unsigned cov = (alpha[i / 2] >> ((i & 1) ? 0 : 4)) & 15;
            if (cov == 15) dst->full = opaque;
            else if (cov) {
                const sgl_color_t bg = {.full = output_pixel(dst->full, bus_order)};
                dst->full = output_pixel(sgl_color_mixer(ink, bg, cov * 17).full, bus_order);
            }
        }
    }
}

static void overlay_letter(const sgl_area_t *area, sgl_color_t *pixels, bool bus_order,
                           int letter, int cx, int cy, const sgl_font_t *font, sgl_color_t ink)
{
    const uint32_t codepoint = letter < 26 ? 'A' + letter : '#';
    const unsigned id = sgl_search_unicode_ch_index(font, codepoint);
    overlay_glyph(area, pixels, bus_order, codepoint, cx - (font->table[id].adv_w + 16) / 32,
                  cy, font, ink);
}

// Compose over outgoing pixels, keeping fixed chrome out of the scrolling cache.
static void draw_letter_rail(const music_index_groups_t *groups, const sgl_area_t *area,
                             sgl_color_t *pixels, bool bus_order, int selected)
{
    if (!groups || area->x2 < MUSIC_INDEX_RAIL_X || area->y2 < MUSIC_INDEX_RAIL_TOP ||
        area->y1 >= MUSIC_INDEX_RAIL_TOP + MUSIC_INDEX_RAIL_H) return;
    const int first = sgl_max(0, (area->y1 - MUSIC_INDEX_RAIL_TOP - 14) *
                                     MUSIC_INDEX_GROUPS / MUSIC_INDEX_RAIL_H);
    const int last = sgl_min(MUSIC_INDEX_GROUPS - 1, (area->y2 - MUSIC_INDEX_RAIL_TOP + 14) *
                                                        MUSIC_INDEX_GROUPS / MUSIC_INDEX_RAIL_H);
    const sgl_color_t muted = sgl_rgb(85, 85, 85);
    const sgl_color_t accent = ui_accent();
    for (int group = first; group <= last; ++group) {
        if (group == selected) continue;
        const sgl_color_t color = (groups->mask & (UINT32_C(1) << group)) ? C_WHITE : muted;
        overlay_letter(area, pixels, bus_order, group, LETTER_RAIL_CENTER_X,
                       rail_letter_center(group), &music_font11_bold, color);
    }
    if (selected >= first && selected <= last)
        overlay_letter(area, pixels, bus_order, selected, LETTER_RAIL_CENTER_X,
                       rail_letter_center(selected), &music_font18_bold, accent);
}

static bool overlay_box(const sgl_area_t *area, sgl_color_t *pixels, bool bus_order,
                        sgl_area_t box, sgl_color_t border_color, uint8_t shadow_alpha)
{
    sgl_area_t clip = box;
    sgl_area_t strip = *area;
    if (!sgl_area_selfclip(&clip, &strip)) return false;
    const int stride = area->x2 - area->x1 + 1;
    const sgl_color_t black = {.full = 0};
    const uint16_t edge = output_pixel(border_color.full, bus_order);
    for (int y = clip.y1; y <= clip.y2; ++y) {
        const bool border = y < box.y1 + 2 || y > box.y2 - 2;
        sgl_color_t *dst = pixels + (y - area->y1) * stride + clip.x1 - area->x1;
        for (int x = clip.x1; x <= clip.x2; ++x, ++dst) {
            if (border || x < box.x1 + 2 || x > box.x2 - 2) dst->full = edge;
            else if (shadow_alpha == 255) dst->full = 0;
            else {
                const sgl_color_t bg = {.full = output_pixel(dst->full, bus_order)};
                dst->full = output_pixel(sgl_color_mixer(black, bg, shadow_alpha).full, bus_order);
            }
        }
    }
    return true;
}

static void draw_letter_bubble(const sgl_area_t *area, sgl_color_t *pixels, bool bus_order, int letter)
{
    const sgl_area_t box = {LETTER_BUBBLE_X, LETTER_BUBBLE_Y,
        LETTER_BUBBLE_X + LETTER_BUBBLE_SIZE - 1, LETTER_BUBBLE_Y + LETTER_BUBBLE_SIZE - 1};
    const sgl_color_t accent = ui_accent();
    if (overlay_box(area, pixels, bus_order, box, accent, 204))
        overlay_letter(area, pixels, bus_order, letter, SCR_W / 2, SCR_H / 2, &music_font96, accent);
}

static void draw_search_keypad_button(const sgl_area_t *area, sgl_color_t *pixels, bool bus_order)
{
    const sgl_area_t box = {MUSIC_SEARCH_BUTTON_X, MUSIC_SEARCH_BUTTON_Y,
        MUSIC_SEARCH_BUTTON_X + MUSIC_SEARCH_BUTTON_W - 1, MUSIC_SEARCH_BUTTON_Y + MUSIC_SEARCH_BUTTON_H - 1};
    if (!overlay_box(area, pixels, bus_order, box, C_WHITE, 255)) return;
    const char label[] = "keypad";
    const int cy = MUSIC_SEARCH_BUTTON_Y + MUSIC_SEARCH_BUTTON_H / 2;
    int x = MUSIC_SEARCH_BUTTON_X + (MUSIC_SEARCH_BUTTON_W - ui_text_width(&music_font20, label, 0)) / 2;
    for (const char *p = label; *p; ++p) {
        overlay_glyph(area, pixels, bus_order, *p, x, cy, &music_font20, C_WHITE);
        const unsigned id = sgl_search_unicode_ch_index(&music_font20, *p);
        x += (music_font20.table[id].adv_w + 8) / 16;
    }
}

void app_overlay_music_controls(const sgl_area_t *area, sgl_color_t *pixels)
{
    if (s_anim.kind || s_hud || s_dlg || s_boot_screen) return;
    const view_t *view = top_view();
    if (view->kind == V_MUSIC_SEARCH && !s_search_keypad) draw_search_keypad_button(area, pixels, true);
    const music_index_groups_t *groups = view_letter_groups(view);
    if (groups) {
        draw_letter_rail(groups, area, pixels, true, s_music_letter);
        if (s_music_letter >= 0) draw_letter_bubble(area, pixels, true, s_music_letter);
    }
}

static void invalidate_music_frames(void)
{
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(s_music_frames); ++i)
        s_music_frames[i].valid = false;
}

static void music_tab(view_t *view, int tab)
{
    view->arg = tab;
    view->scroll = 0;
    view->hscroll = 0;
    view->hcontent = 0;
    view->h_top = 0;
    view->h_bot = 0;
    view->bars_top = 0;
    view->bars_bot = 0;
    view->music_group = -1;
    view->focus_row = view->locate_current ? local_music_locate(tab, &view->music_group) : -1;
}
#endif

/* --------------------------------------------------------------- the pages */
static int view_artist_index(const view_t *view)
{
#ifndef SGL_PLAYER_LIVE_BACKEND
    if (strcmp(artist_at(view->arg), view->name) == 0) return view->arg;
    for (int i = 0; i < artist_count(); i++)
        if (strcmp(artist_at(i), view->name) == 0) return i;
#endif
    return view->arg;
}

static void paint_one(sgl_surf_t *surf, sgl_area_t *area, view_t *v, int dx)
{
    s_painting = v;
    s_hit_top = 0;
    s_hit_bot = 460;
    ui_set_offset(dx);
    switch (v->kind) {
    case V_HOME:     pg_home(surf, area); break;
    case V_MUSIC:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        pg_music(surf, area, v->arg, v->music_group);
#else
        pg_music(surf, area, M.tab, -1);
#endif
        break;
    case V_ALBUM:    pg_album(surf, area, v->arg); break;
    case V_ARTIST:   pg_artist(surf, area, view_artist_index(v)); break;
    case V_NP:       pg_np(surf, area); break;
    case V_FILES:    pg_files(surf, area); break;
    case V_EQ:       pg_eq(surf, area); break;
    case V_SETTINGS: pg_settings(surf, area); break;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    case V_USB: pg_usb(surf, area); break;
    case V_USB_OPTIONS: pg_usb_options(surf, area); break;
    case V_USB_CONFIRM: pg_usb_confirm(surf, area, v->arg); break;
    case V_USB_VOLUME: pg_usb_volume(surf, area); break;
    case V_USB_MIC: pg_usb_mic(surf, area); break;
    case V_USB_DRIVER: pg_usb_driver(surf, area); break;
#endif
    case V_PLAYBACK: pg_playback(surf, area); break;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    case V_BT:       pg_bluetooth(surf, area); break;
    case V_BT_SETTINGS: pg_bluetooth_settings(surf, area); break;
    case V_CORNER_SETTINGS: pg_corner_settings(surf, area); break;
    case V_CORNER_LEARN: pg_corner_learn(surf, area, v->arg != 0); break;
    case V_MUSIC_SEARCH: pg_music_search(surf, area, s_search_keypad); break;
#endif
    default: break;
    }
    ui_set_offset(0);
    s_painting = NULL;
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
enum { MUSIC_FRAME_BYTES = (SCR_W * SCR_H * sizeof(sgl_color_t) + 127U) & ~127U };

static void capture_slide_page(sgl_color_t *pixels, view_t *view, bool aligned)
{
    sgl_area_t full = {0, 0, SCR_W - 1, SCR_H - 1};
    sgl_surf_t surf = {
        .x1 = 0, .y1 = 0, .x2 = SCR_W - 1, .y2 = SCR_H - 1,
        .w = SCR_W, .h = SCR_H, .size = SCR_W * SCR_H, .buffer = pixels, .dirty = &full,
    };
    s_reg = false;
    memset(pixels, 0, SCR_W * SCR_H * sizeof(*pixels));
#if defined(ESP_PLATFORM)
    if (aligned) display_ppa_frame(&surf, MUSIC_FRAME_BYTES);
#else
    (void)aligned;
#endif
    paint_one(&surf, &full, view, 0);
#if defined(ESP_PLATFORM)
    if (aligned) display_ppa_frame(NULL, 0);
#endif
    const music_index_groups_t *groups = view_letter_groups(view);
    if (groups || view->kind == V_MUSIC_SEARCH) {
        int x, y, w, h;
        sgl_color_t color;
        if (view_scrollbar_rect(view, &x, &y, &w, &h, &color)) ui_fill(&surf, &full, x, y, w, h, color);
        draw_letter_rail(groups, &full, pixels, false, -1);
        if (view->kind == V_MUSIC_SEARCH && !s_search_keypad) draw_search_keypad_button(&full, pixels, false);
    }
#ifdef SGL_PLAYER_FLASH_ASSETS
    {
        uint32_t *words = (uint32_t *)pixels;
        const size_t pairs = (size_t)(SCR_W * SCR_H) / 2U;
        for (size_t i = 0; i < pairs; ++i) {
            const uint32_t v = words[i];
            words[i] = ((v & 0x00FF00FFU) << 8) | ((v & 0xFF00FF00U) >> 8);
        }
    }
#endif
}

static sgl_color_t *music_frame(view_t *view, bool *built)
{
    const int track = cur_trk()->id;
    const int songs = track_count();
    const uint32_t artwork = local_thumbnail_revision();
    const bool playing = pl_is_playing();
    unsigned slot = 0;
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(s_music_frames); ++i) {
        if (s_music_frames[i].valid && s_music_frames[i].tab == view->arg) {
            slot = i;
            break;
        }
        if (!s_music_frames[i].valid || s_music_frames[i].used < s_music_frames[slot].used) slot = i;
    }
    s_music_frames[slot].used = ++s_music_frame_use;
    if (s_music_frames[slot].valid && s_music_frames[slot].focus_row == view->focus_row &&
        s_music_frames[slot].tab == view->arg && s_music_frames[slot].group == view->music_group &&
        s_music_frames[slot].scroll == view->scroll && s_music_frames[slot].artwork == artwork &&
        s_music_frames[slot].track == track && s_music_frames[slot].accent == M.accent &&
        s_music_frames[slot].songs == songs && s_music_frames[slot].playing == playing &&
        s_music_frames[slot].volume == M.volume) {
        view->scroll = s_music_frames[slot].resolved_scroll;
        view->focus_row = -1;
        return s_music_frames[slot].pixels;
    }
    if (!s_music_frames[slot].pixels) {
#if defined(ESP_PLATFORM)
        s_music_frames[slot].pixels = heap_caps_aligned_alloc(128, MUSIC_FRAME_BYTES,
                                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        s_music_frames[slot].pixels = heap_caps_malloc(MUSIC_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    }
    sgl_color_t *pixels = s_music_frames[slot].pixels;
    if (!pixels) return NULL;
    const int scroll = view->scroll;
    const int focus = view->focus_row;
    capture_slide_page(pixels, view, true);
    s_music_frames[slot].tab = view->arg;
    s_music_frames[slot].group = view->music_group;
    s_music_frames[slot].scroll = scroll;
    s_music_frames[slot].focus_row = focus;
    s_music_frames[slot].resolved_scroll = view->scroll;
    s_music_frames[slot].artwork = artwork;
    s_music_frames[slot].track = track;
    s_music_frames[slot].accent = M.accent;
    s_music_frames[slot].songs = songs;
    s_music_frames[slot].playing = playing;
    s_music_frames[slot].volume = M.volume;
    s_music_frames[slot].valid = true;
    *built = true;
    return pixels;
}

static void warm_music_frames(void)
{
    if (s_anim.kind) return;
    if (top_view()->kind != V_MUSIC) {
        for (unsigned i = 0; i < SGL_ARRAY_SIZE(s_music_frames); ++i) {
            heap_caps_free(s_music_frames[i].pixels);
            s_music_frames[i].pixels = NULL;
            s_music_frames[i].valid = false;
        }
        return;
    }
    if (app_render_interactive() || !s_thumb_ready || s_dirty || s_now < s_next_warm_time) return;
    s_next_warm_time = s_now + 45;
    bool built = false;
    const int offsets[] = {0, 1, -1};
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(offsets) && !built; ++i) {
        view_t view = *top_view();
        if (i) music_tab(&view, (view.arg + offsets[i] + MUSIC_TABS) % MUSIC_TABS);
        music_frame(&view, &built);
    }
}

static void prepare_slide(void)
{
    if (!s_anim.kind || s_slide.captured) return;
    s_slide.captured = true;
    if (s_anim.kind == SLIDE_TAB) {
        bool built = false;
        s_slide.frame[0] = music_frame(top_view(), &built);
        s_slide.frame[1] = music_frame(&s_slide.target_music, &built);
    } else {
        s_slide.pixels = heap_caps_malloc(2 * SCR_W * SCR_H * sizeof(sgl_color_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_slide.pixels) return;
        view_t *parent = &s_st[s_sn - 2];
        const bool push = s_anim.kind == 1;
        s_slide.direction = push ? 1 : -1;
        sgl_color_t *second = s_slide.pixels + SCR_W * SCR_H;
        capture_slide_page(s_slide.pixels, push ? parent : &s_anim.popped, false);
        capture_slide_page(second, push ? top_view() : parent, false);
        s_slide.frame[0] = s_slide.pixels;
        s_slide.frame[1] = second;
    }
    s_anim.t0 = s_now;
}

static void paint_slide_span(sgl_surf_t *surf, int x, int y, const sgl_color_t *src, size_t count,
                             bool rgb888)
{
    if (rgb888) {
#ifdef SGL_PLAYER_FLASH_ASSETS
        const bool bus_order = true;
#else
        const bool bus_order = false;
#endif
        ui_rgb888_565_span(ui_rgb888_pixel(surf, x, y), src, count, bus_order);
    } else {
        memcpy(sgl_surf_get_buf(surf, x - surf->x1, y - surf->y1), src, count * sizeof(*src));
    }
}

static void paint_slide(sgl_surf_t *surf, const sgl_area_t *area)
{
    const bool tab = s_anim.kind == SLIDE_TAB;
    const uint32_t duration = tab ? SLIDE_SETTLE : SLIDE_PAGE;
    const float elapsed = (float)sgl_min(s_now - s_anim.t0, duration) / duration;
    const float eased = 1.0f - (1.0f - elapsed) * (1.0f - elapsed) * (1.0f - elapsed);
    const int target = !tab || s_slide.commit ? SCR_W : 0;
    const int shift = s_slide.held ? s_slide.offset : s_slide.offset + (int)((target - s_slide.offset) * eased);
    const int seam = s_slide.direction > 0 ? SCR_W - shift : shift;
    const int left_slot = s_slide.direction > 0 ? 0 : 1;
    const int right_slot = 1 - left_slot;
    const int left_source_offset = s_slide.direction > 0 ? shift : SCR_W - shift;
    const int x_end = area->x2 + 1;
    const bool rgb888 = ui_rgb888_active(surf);

    for (int y = area->y1; y <= area->y2; ++y) {
        const sgl_color_t *left = s_slide.frame[left_slot] + y * SCR_W;
        const sgl_color_t *right = s_slide.frame[right_slot] + y * SCR_W;
        const int left_end = sgl_min(x_end, seam);
        const int right_start = sgl_max(area->x1, seam);
        if (left_end > area->x1) {
            paint_slide_span(surf, area->x1, y, left + area->x1 + left_source_offset,
                             left_end - area->x1, rgb888);
        }
        if (right_start < x_end) {
            paint_slide_span(surf, right_start, y, right + right_start - seam,
                             x_end - right_start, rgb888);
        }
#ifdef SGL_PLAYER_FLASH_ASSETS
        if (!rgb888 && !app_frame_bus_order()) {
            sgl_color_t *row = sgl_surf_get_buf(surf, area->x1 - surf->x1, y - surf->y1);
            for (int x = area->x1; x < x_end; ++x, ++row) row->full = __builtin_bswap16(row->full);
        }
#endif
    }
}

static void slide_tab(int tab, int direction, int offset, bool held)
{
    s_anim.kind = SLIDE_TAB;
    s_anim.t0 = s_now;
    s_slide.direction = direction;
    s_slide.target_music = *top_view();
    music_tab(&s_slide.target_music, tab);
    s_slide.offset = sgl_clamp(offset, 0, SCR_W);
    s_slide.held = held;
    s_slide.commit = !held;
    mark_dirty();
}
#endif

/* what the given page will draw, so the asset cache can preload exactly that */
#ifndef SGL_PLAYER_FLASH_ASSETS
static void assets_for(const view_t *v, int *ids, int *n)
{
    switch (v->kind) {
    case V_HOME:
        ids[(*n)++] = ASSET_HOME_0 + M.accent;
        break;
    case V_MUSIC:
        if (M.tab == 0) for (int i = 0; i < TR_N; i++) ids[(*n)++] = ASSET_THUMB_0 + i;
        else if (M.tab == 1) for (int i = 0; i < ALB_N; i++) ids[(*n)++] = ASSET_CV200_0 + i;
        break;
    case V_ALBUM:
        if (v->arg >= 0 && v->arg < ALB_N) ids[(*n)++] = ASSET_CV200_0 + ALB[v->arg].cover;
        break;
    case V_ARTIST: {
        int idx = view_artist_index(v);
        for (int k = 0; k < TR_N; k++) {
            if (!trk_alive(k) || strcmp(TR[k].artist, artist_at(idx)) != 0) continue;
            for (int a = 0; a < ALB_N; a++)
                if (strcmp(ALB[a].name, TR[k].album) == 0) {
                    bool dup = false;
                    for (int j = 0; j < *n; j++) if (ids[j] == ASSET_CV200_0 + ALB[a].cover) dup = true;
                    if (!dup) ids[(*n)++] = ASSET_CV200_0 + ALB[a].cover;
                }
        }
        break;
    }
    case V_NP:
        ids[(*n)++] = ASSET_CV460_0 + ALB[track_album_index(cur_trk()->id)].cover;
        break;
    default:
        break;
    }
}
#endif

static void painter(sgl_surf_t *surf, sgl_area_t *area, sgl_obj_t *obj)
{
    sgl_area_t strip;
    bool first;

    if (!sgl_surf_clip(surf, area, &strip)) return;
    area = &strip;
#if defined(ESP_PLATFORM)
    if (s_volume_partial && panel_volume_backdrop(surf, area, true)) {
        pg_volume_controls(surf, area);
        return;
    }
#endif
    if (s_boot_screen) {
        ui_fill(surf, area, 0, 0, SCR_W, SCR_H, sgl_rgb(0, 0, 0));
        ui_text_center(surf, area, SCR_W / 2, (SCR_H - 62) / 2, 62,
                       ui_font(46), C_WHITE, "SGL Player", 0);
        return;
    }
    /* 整屏重画时首条顺带重建命中框；平移补画只覆盖一条，不能当成首条。 */
    first = (!s_shift_painting && area->x1 == 0 && area->y1 == 0);

    (void)obj;

    if (first) {
        s_nhits = 0;
        s_nsl = 0;
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
        s_album_grid.count = s_album_grid.next = 0;
        ++s_album_grid.generation;
        s_album_grid.full_at = s_now;
#endif
        if (s_anim.kind == 0) {
            view_t *tv = top_view();
            tv->bars_top = 0;
            tv->bars_bot = 0;
        }
    }
    s_reg = first && s_anim.kind == 0;

#ifndef SGL_PLAYER_FLASH_ASSETS
    int ids[24], nids = 0;
    if (s_anim.kind == 1) {
        assets_for(&s_st[s_sn - 2], ids, &nids);
        assets_for(&s_st[s_sn - 1], ids, &nids);
    } else if (s_anim.kind == 2) {
        assets_for(&s_st[s_sn - 1], ids, &nids);
        assets_for(&s_anim.popped, ids, &nids);
    } else {
        assets_for(&s_st[s_sn - 1], ids, &nids);
    }
    assets_set(ids, nids);
#endif

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_anim.kind && s_slide.frame[0] && s_slide.frame[1]) {
        paint_slide(surf, area);
    } else if (s_anim.kind == SLIDE_TAB) {
        paint_one(surf, area, top_view(), 0);
    } else
#endif
    if (s_anim.kind != 0) {
        uint32_t dt = s_now - s_anim.t0;
        float t = (float)dt / 280.0f;
        float e;
        int off;

        if (t > 1.0f) t = 1.0f;
        e = t * t * (3.0f - 2.0f * t);
        if (s_anim.kind == 1) {
            off = (int)(60.0f * (1.0f - e));
            if (s_sn >= 2) paint_one(surf, area, &s_st[s_sn - 2], 0);
            paint_one(surf, area, &s_st[s_sn - 1], off);
        } else {
            paint_one(surf, area, &s_st[s_sn - 1], 0);
            paint_one(surf, area, &s_anim.popped, (int)(60.0f * e));
        }
    } else {
        paint_one(surf, area, &s_st[s_sn - 1], 0);
    }

    if (first) s_reg = true;
    /* the volume HUD and the delete dialog are modal layers: they replace the
     * tap targets of the page underneath (the DOM does this with z-index) */
    if (first && (s_dlg || s_hud)) {
        s_nhits = 0;
        s_nsl = 0;
    }
    if (s_dlg) pg_dialog(surf, area, s_dlg_items);
    else if (s_hud) {
        pg_volume(surf, area);
        if (first) s_volume_shown = M.volume;
    }
    if (s_toast_on) pg_toast(surf, area, s_toast);
    if (first) s_reg = false;
}

/* ----------------------------------------------------------- actions ----- */
static void do_action(int act, intptr_t a1, intptr_t a2)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (top_view()->kind == V_HOME && usb_mode_current() != USB_LOCAL && act != A_GO_USB) {
        toast("return to local playback first");
        return;
    }
#endif
    switch (act) {
    case A_BACK:
        back();
        break;
    case A_GO_NP:
        go_np();
        break;
    case A_GO_MUSIC:
        push_kind(V_MUSIC, M.tab, NULL);
        break;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    case A_GO_CURRENT_MUSIC:
        if (!s_anim.kind) {
            push_kind(V_MUSIC, 0, NULL);
            top_view()->locate_current = true;
            music_tab(top_view(), local_music_playing_scope());
        }
        break;
    case A_MUSIC_FOLDER:
        if (!s_anim.kind) {
            const bool locate = top_view()->locate_current;
            push_kind(V_MUSIC, PL_TRACKS_FOLDER, NULL);
            top_view()->music_group = (int)a1;
            top_view()->locate_current = locate;
        }
        break;
#endif
    case A_GO_FILES:
        fs_home();
        push_kind(V_FILES, 0, NULL);
        break;
    case A_GO_SETTINGS:
        push_kind(V_SETTINGS, 0, NULL);
        break;
    case A_GO_PLAYBACK:
        push_kind(V_PLAYBACK, 0, NULL);
        break;
    case A_PB_GAIN:
        pl_set_pb_gain((int)a1);
        mark_dirty();
        break;
    case A_PB_AMP:
        pl_set_pb_amp((int)a1);
        mark_dirty();
        break;
    case A_PB_FILTER:
        pl_set_pb_filter((int)a1);
        mark_dirty();
        break;
    case A_PB_HPF:
        pl_set_pb_high_pass(!M.pb.high_pass);
        mark_dirty();
        break;
    case A_PB_BAL_RESET:
        pl_set_pb_balance(0);
        mark_dirty();
        break;
    case A_PB_CURVE:
        pl_set_pb_curve((int)a1);
        mark_dirty();
        break;
    case A_PB_RAMP:
        pl_set_pb_ramp((int)a1);
        mark_dirty();
        break;
    case A_PB_AMUTE:
        pl_set_pb_auto_mute(!M.pb.auto_mute);
        mark_dirty();
        break;
    case A_PB_RESET:
        pl_reset_pb_settings();
        toast("defaults restored");
        break;
    case A_GO_EQ:
        push_kind(V_EQ, 0, NULL);
        break;
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    case A_GO_USB:
        push_kind(V_USB, 0, NULL);
        break;
    case A_USB_OPTIONS:
        push_kind(V_USB_OPTIONS, 0, NULL);
        break;
    case A_USB_MODE:
        push_kind(V_USB_CONFIRM, (int)a1, NULL);
        break;
    case A_USB_HOLD_HINT:
        break;
    case A_USB_HOLD:
        if (!usb_mode_request((usb_mode_t)a1)) toast("eject on the computer first");
        mark_dirty();
        break;
    case A_USB_READ_ONLY:
        if (!usb_mode_set_read_only(a1 != 0)) toast("eject on the computer first");
        mark_dirty();
        break;
    case A_USB_HOST_VOLUME:
        if (!usb_mode_set_host_volume(a1 != 0)) toast("could not save volume control");
        mark_dirty();
        break;
    case A_USB_RESCAN:
        if (!usb_mode_set_rescan(a1 != 0)) toast("could not save library setting");
        mark_dirty();
        break;
    case A_USB_PLUG_MODE:
        if (!usb_mode_cycle_plug_mode()) toast("could not save default mode");
        mark_dirty();
        break;
    case A_USB_VOLUME: push_kind(V_USB_VOLUME, 0, NULL); break;
    case A_USB_MIC: push_kind(V_USB_MIC, 0, NULL); break;
    case A_USB_DRIVER: push_kind(V_USB_DRIVER, 0, NULL); break;
    case A_GO_CORNER_SETTINGS:
        push_kind(V_CORNER_SETTINGS, 0, NULL);
        break;
    case A_CORNER_TOGGLE:
        if (!corner_gesture_available()) break;
        if (corner_gesture_trained()) {
            corner_gesture_toggle();
            mark_dirty();
            break;
        }
        // A profile must be learned before screen-off control can be enabled.
        /* fall through */
    case A_CORNER_LEARN:
        if (!corner_gesture_available() || s_anim.kind) break;
        if (top_view()->kind == V_CORNER_LEARN) {
            top_view()->arg = 1;
            corner_gesture_start_learning();
            mark_dirty();
        } else {
            const bool learning = !corner_gesture_trained();
            if (learning) corner_gesture_start_learning();
            push_kind(V_CORNER_LEARN, learning, NULL);
        }
        break;
    case A_GO_BT_SETTINGS:
        push_kind(V_BT_SETTINGS, 0, NULL);
        break;
    case A_GO_BT:
    case A_BT_RECEIVE:
        if (receiving_audio()) go_np();
        else if (local_select_bluetooth(BT_AUDIO_RECEIVE)) push_kind(V_BT, 0, NULL);
        else toast("bluetooth unavailable");
        break;
    case A_BT_SEND:
    case A_BT_STOP:
        if (!local_select_bluetooth(act == A_BT_SEND ? BT_AUDIO_SEND : BT_AUDIO_OFF)) {
            toast("bluetooth unavailable");
        }
        if (act == A_BT_STOP && top_view()->kind == V_BT) pop_page();
        top_view()->scroll = 0;
        mark_dirty();
        break;
    case A_BT_PEER:
        bt_audio_connect((int)a1);
        break;
    case A_BT_REMOTE:
        bt_audio_remote((int)a1);
        break;
    case A_BT_SCAN:
        bt_audio_scan();
        break;
    case A_KEY_MODE:
        local_toggle_key_mode();
        mark_dirty();
        break;
    case A_LETTER_INDEX:
        local_toggle_letter_index();
        invalidate_music_frames();
        for (int i = 0; i < s_sn; ++i) {
            if (s_st[i].kind == V_MUSIC && s_st[i].music_group < 0) s_st[i].scroll = 0;
        }
        mark_dirty();
        break;
    case A_GO_MUSIC_SEARCH:
        music_search_clear();
        s_search_keypad = true;
        push_kind(V_MUSIC_SEARCH, 0, NULL);
        break;
    case A_SEARCH_KEY:
        music_search_input((int)a1);
        top_view()->scroll = 0;
        mark_dirty();
        break;
    case A_SEARCH_KEYPAD:
        s_search_keypad = !s_search_keypad;
        mark_dirty();
        break;
#elif defined(SGL_PLAYER_LIVE_BACKEND)
    case A_TOAST_VIDEOS:
    case A_TOAST_PICTURES:
    case A_TOAST_RADIO:
    case A_DEVICE_SETTINGS:
    case A_NAS_LIBRARY:
    case A_MORE_APPS:
        if (!sgl_open_feature(act)) toast("feature unavailable");
        break;
#else
    case A_TOAST_VIDEOS:
        toast("videos is not in this demo");
        break;
    case A_TOAST_PICTURES:
        toast("pictures is not in this demo");
        break;
    case A_TOAST_RADIO:
        toast("radio is not in this demo");
        break;
#endif
    case A_TAB:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (top_view()->kind == V_MUSIC && (int)a1 != top_view()->arg) {
            const int distance = ((int)a1 - top_view()->arg + MUSIC_TABS) % MUSIC_TABS;
            slide_tab((int)a1, distance <= MUSIC_TABS / 2 ? 1 : -1, 0, false);
        } else if (top_view()->kind == V_MUSIC && top_view()->music_group >= 0) {
            top_view()->music_group = -1;
            top_view()->focus_row = -1;
            top_view()->scroll = 0;
            mark_dirty();
        }
#else
        M.tab = (int)a1;
        top_view()->scroll = 0;
        mark_dirty();
#endif
        break;
    case A_TRACK: {
        const view_t *view = top_view();
        int group = view->kind == V_ARTIST ? view_artist_index(view) : view->arg;
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (view->kind == V_MUSIC) group = view->music_group;
#endif
        pl_play_track((int)a1, (pl_track_scope_t)a2, group);
        go_np();
        break;
    }
    case A_PLAY_ALL:
        pl_play_album((int)a1);
        go_np();
        break;
    case A_ALBUM:
        push_kind(V_ALBUM, (int)a1, NULL);
        break;
    case A_ARTIST:
        push_kind(V_ARTIST, (int)a1, artist_at((int)a1));
        break;
    case A_PP:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (receiving_audio()) { bt_audio_remote(BT_AUDIO_PLAY_PAUSE); break; }
#endif
        pl_toggle();
        mark_dirty();
        break;
    case A_NEXT:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (receiving_audio()) { bt_audio_remote(BT_AUDIO_NEXT); break; }
#endif
        pl_next(1);
        mark_dirty();
        break;
    case A_PREV:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (receiving_audio()) { bt_audio_remote(BT_AUDIO_PREVIOUS); break; }
#endif
        pl_prev_or_restart();
        mark_dirty();
        break;
    case A_VOL:
        app_show_volume();
        break;
    case A_HUD_CLOSE:
        s_hud = false;
        mark_dirty();
        break;
    case A_SHUF:
        pl_set_shuffle(!M.shuffle);
        if (M.shuffle) toast("shuffle on");
        mark_dirty();
        break;
    case A_REPEAT: {
        static const char *const labels[] = {"repeat off", "repeat all", "repeat one"};
        M.repeat = (M.repeat + 1) % 3;
        toast(labels[M.repeat]);
        break;
    }
    case A_SLEEP:
        pl_cycle_sleep();
        mark_dirty();
        break;
#ifndef SGL_PLAYER_FLASH_ASSETS
    case A_TONE:
        M.tone = !M.tone;
        mark_dirty();
        break;
#endif
    case A_ACCENT:
        pl_set_accent((int)a1);
        mark_dirty();
        break;
    case A_PRESET:
        pl_apply_preset((int)a1);
        mark_dirty();
        break;
    case A_FILE: {
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (top_view()->kind != V_FILES || (uint32_t)a2 != local_file_state().revision) break;
        const int index = (int)a1;
        const fsnode *n = local_file_at(index);
        if (!n) break;
        if (n->kind == 1) {
            if (local_file_enter(index)) {
                s_inertia_on = false;
                top_view()->scroll = 0;
            }
            mark_dirty();
        } else if (n->track >= 0) {
            pl_play_track(n->track, PL_TRACKS_FOLDER, -1);
            go_np();
        } else {
            toast("no audio preview");
        }
#else
        fsnode *n = (fsnode *)a1;

        if (n->kind == 1) {
            if (fs_enter(n)) top_view()->scroll = 0;
            mark_dirty();
        } else if (n->kind == 2) {
            toast("locked");
        } else if (M.sel_mode) {
            fs_toggle_select(n);
            mark_dirty();
        } else if (n->track >= 0) {
            pl_play_track(n->track, PL_TRACKS_FOLDER, 0);
            go_np();
        } else {
            toast("no audio preview");
        }
#endif
        break;
    }
    case A_FILE_LP: {
        fsnode *n = (fsnode *)a1;

        if (n->kind == 0) {
            M.sel_mode = true;
            fs_toggle_select(n);
            mark_dirty();
        }
        break;
    }
    case A_PLAY_SEL:
        if (fs_sel_count() > 0) {
            pl_play_selection();
            go_np();
        } else {
            toast("no audio selected");
        }
        break;
    case A_ADD: {
        char b[40];
        snprintf(b, sizeof(b), "added %d to playlist", fs_sel_count());
        toast(b);
        fs_clear_select();
        mark_dirty();
        break;
    }
    case A_DELETE:
        if (fs_sel_count() > 0) {
            s_dlg = true;
            s_dlg_items = fs_sel_count();
            mark_dirty();
        }
        break;
    case A_DLG_YES:
        fs_delete_selection();
        s_dlg = false;
        toast("deleted");
        mark_dirty();
        break;
    case A_DLG_NO:
        s_dlg = false;
        mark_dirty();
        break;
    case A_CTL_BACK:
        back();
        break;
    case A_LYR_CLOSE:
        M.ly = false;
        mark_dirty();
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------- sliders ---- */
static void apply_slider(int idx, int x, int y)
{
    slider_t *s = &s_sl[idx];
    float v;

    if (s->id == SL_VOL) {
        v = 1.0f - (float)(y - s->y) / (float)s->h;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        pl_set_volume((int)lroundf(v * VOL_MAX));
        app_show_volume();
        return;
    } else if (s->id == SL_PG) {
        v = (float)(x - s->x) / (float)s->w;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        const int position = (int)(v * pl_duration_ms());
        if (s_seek_preview_ms != position) s_seek_dirty = true;
        s_seek_preview_ms = position;
        s_ctl_t0 = s_now;
        return;
    } else if (s->id == SL_BR) {
        v = (float)(x - s->x) / (float)s->w;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        pl_set_brightness(30 + (int)lroundf(v * 70.0f));
    } else if (s->id == SL_BAL) {
        v = (float)(x - s->x) / (float)s->w;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        int half_db = fabsf(v - 0.5f) < 0.035f
            ? 0 : (int)lroundf((v - 0.5f) * (float)(2 * PB_BALANCE_MAX_HALF_DB));
        pl_set_pb_balance(half_db);
    } else if (s->id == SL_VOL_MAX) {
        v = (float)(x - s->x) / (float)s->w;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        pl_set_pb_max_volume(PB_VOL_MAX_MIN_PCT + (int)lroundf(v * 16.0f) * 5);
    } else if (s->id == SL_VOL_MIN) {
        v = (float)(x - s->x) / (float)s->w;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        pl_set_pb_min_volume((int)lroundf(v * 8.0f) * 5);
    } else if (s->id == SL_USB_VOL) {
        v = sgl_max(0.0f, sgl_min(1.0f, (float)(x - s->x) / (float)s->w));
        pl_set_volume((int)lroundf(v * VOL_MAX));
    } else {
        int band = s->id - SL_EQ0;
        v = 1.0f - (float)(y - s->y) / (float)s->h;
        if (v < 0.0f) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        pl_set_eq(band, (int)lroundf(-6.0f + v * 12.0f));
    }
    mark_dirty();
}

/* ---------------------------------------------------------------- input --- */
#ifdef SGL_PLAYER_LOCAL_BACKEND
bool app_corner_learning(void)
{
    const view_t *view = top_view();
    return view->kind == V_CORNER_LEARN && view->arg != 0;
}

bool app_corner_resizing(void)
{
    return s_g.active && s_g.corner != CORNER_NONE && s_g.moved;
}

int app_corner_preview_radius(int corner)
{
    return app_corner_resizing() && (int)s_g.corner == corner
        ? s_g.corner_preview : corner_gesture_radius((corner_id_t)corner);
}

static void resize_corner(int x, int y)
{
    const int dx = x - s_g.x0;
    const int dy = y - s_g.y0;
    if (!s_g.moved && dx * dx + dy * dy < 64) return;
    s_g.moved = true;
    const int index = s_g.corner - CORNER_TOP_LEFT;
    const int inward_x = (index & 1) ? -dx : dx;
    const int inward_y = (index & 2) ? -dy : dy;
    const int delta = (int)lroundf((inward_x + inward_y) * 0.7071068f);
    s_g.corner_preview = sgl_clamp(s_g.corner_radius + delta, CORNER_RADIUS_MIN_PX, CORNER_RADIUS_MAX_PX);
}
#endif

void app_input_down(int x, int y)
{
    view_t *v;
    const bool was_inertia = s_inertia_on || s_hinertia_on;

    if (s_anim.kind) return;
    s_inertia_on = false;
    s_hinertia_on = false;
    memset(&s_g, 0, sizeof(s_g));
    s_g.active = true;
    s_g.caught_inertia = was_inertia;
    s_g.x0 = s_g.x = x;
    s_g.y0 = s_g.y = y;
    s_g.t0 = s_g.lt = s_now;
    /* 惯性滑行期间命中框尚未重建，此时点按只用来刹停惯性，不误触行项。 */
    s_g.hit = was_inertia ? -1 : find_hit(x, y);
    s_g.lp_hit = was_inertia ? -1 : find_lp(x, y);
    s_g.sl = was_inertia ? -1 : find_slider(x, y);

    v = top_view();
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const music_index_groups_t *letters = view_letter_groups(v);
    if (!s_dlg && !s_hud && letters && x >= MUSIC_INDEX_RAIL_X &&
        y >= MUSIC_INDEX_RAIL_TOP && y < MUSIC_INDEX_RAIL_TOP + MUSIC_INDEX_RAIL_H) {
        s_g.letter_rail = true;
        s_g.hit = s_g.lp_hit = s_g.sl = -1;
        s_p_act = A_NONE;
        select_music_letter(letter_at_y(letters, y));
        return;
    }
    select_music_letter(-1);
#endif
    s_g.scroll0 = v->scroll;
    s_g.scrollable = (y >= v->sc_top && y < v->sc_bottom &&
                      v->content > v->sc_bottom - v->sc_top + 2);
    s_g.hscroll0 = v->hscroll;
    s_g.hscrollable = (v->h_bot > v->h_top && y >= v->h_top && y < v->h_bot &&
                       v->hcontent > SCR_W);
    if (s_dlg || s_hud) {
        s_g.scrollable = false;
        s_g.hscrollable = false;
        s_g.modal = true;
    }
    s_g.vol0 = M.volume;

    if (s_g.hit >= 0) {
        s_p_act = s_hits[s_g.hit].act;
        s_p_a1 = s_hits[s_g.hit].a1;
    } else {
        s_p_act = A_NONE;
        s_p_a1 = 0;
    }

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (!s_g.modal && s_p_act == A_CORNER_RESIZE) {
        s_g.corner = (corner_id_t)s_p_a1;
        s_g.corner_radius = s_g.corner_preview = corner_gesture_radius(s_g.corner);
    }
#endif
    if (s_g.sl >= 0) apply_slider(s_g.sl, x, y);
    if (M.c && top_view()->kind == V_NP) s_ctl_t0 = s_now;
    redraw_press(s_p_act);
}

void app_input_move(int x, int y)
{
    int dx, dy;

    if (!s_g.active) return;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_anim.kind && !(s_anim.kind == SLIDE_TAB && s_slide.held)) return;
#else
    if (s_anim.kind) return;
#endif
    dx = x - s_g.x0;
    dy = y - s_g.y0;
    s_g.x = x;
    s_g.y = y;

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_g.letter_rail) {
        const music_index_groups_t *letters = view_letter_groups(top_view());
        if (letters) select_music_letter(letter_at_y(letters, y));
        return;
    }
    if (s_g.corner != CORNER_NONE) {
        const bool moving = s_g.moved;
        const int previous = s_g.corner_preview;
        resize_corner(x, y);
        if (moving != s_g.moved || previous != s_g.corner_preview) mark_dirty();
        return;
    }
#endif
    if (s_g.sl >= 0) {
        apply_slider(s_g.sl, x, y);
        return;
    }
    if (s_g.axis == 0 && (abs(dx) > 8 || abs(dy) > 8)) {
        const int prev_p_act = s_p_act;
        s_g.axis = (abs(dx) > abs(dy)) ? 1 : 2;
        s_g.moved = true;
        s_p_act = A_NONE;
        redraw_press(prev_p_act);
    }
    if (s_g.axis == 1 && !s_g.modal && s_g.hscrollable &&
        !(s_g.hscroll0 == 0 && dx > 0 && !s_g.hscrolled)) {
        view_t *v = top_view();
        int max = v->hcontent - SCR_W;
        int ns = s_g.hscroll0 - dx;
        uint32_t dt = s_now - s_g.lt;
        float dv;

        if (max < 0) max = 0;
        if (ns > max) ns = max;
        if (ns < 0) ns = 0;
        dv = (float)(ns - v->hscroll);
        if (dt > 0) s_g.vhscroll = s_g.vhscroll * 0.7f + (dv / (float)dt) * 0.3f;
        if (ns != v->hscroll) {
            v->hscroll = ns;
            mark_dirty_hscroll();
        }
        s_g.hscrolled = true;
        s_g.lt = s_now;
        return;
    }
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_g.axis == 1 && !s_g.modal && top_view()->kind == V_MUSIC) {
        const int direction = dx < 0 ? 1 : -1;
        const int tab = top_view()->arg;
        if (!s_anim.kind && ((direction == 1 && dx < -8) || (tab > 0 && dx > 8))) {
            slide_tab((tab + direction + MUSIC_TABS) % MUSIC_TABS, direction, abs(dx), true);
        } else if (s_anim.kind == SLIDE_TAB && s_slide.held) {
            s_slide.offset = sgl_clamp(-dx * s_slide.direction, 0, SCR_W);
            mark_dirty();
        }
        return;
    }
#endif
    if (s_g.axis == 2) {
        view_t *v = top_view();

        if (v->kind == V_NP && !M.ly && s_g.x0 > 372) {
            s_g.vg = true;
            pl_set_volume(s_g.vol0 - dy / 16);
            app_show_volume();
        } else if (s_g.scrollable) {
            int max = v->content - (v->sc_bottom - v->sc_top);
            int ns = s_g.scroll0 - dy;
            uint32_t dt = s_now - s_g.lt;
            float dv;

            if (ns > max) ns = max;
            if (ns < 0) ns = 0;
            dv = (float)(ns - v->scroll);
            if (dt > 0) s_g.vscroll = s_g.vscroll * 0.7f + (dv / (float)dt) * 0.3f;
            if (ns != v->scroll) {
                v->scroll = ns;
                mark_dirty_scroll();
            }
            s_g.lt = s_now;
        }
    }
}

void app_input_up(int x, int y)
{
    int dx, dy;
    view_t *v;

    if (!s_g.active) return;
    s_g.active = false;
    const int prev_p_act = s_p_act;
    s_p_act = A_NONE;
    redraw_press(prev_p_act);

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_g.letter_rail) {
        s_g.letter_rail = false;
        view_t *view = top_view();
        const music_index_groups_t *letters = view_letter_groups(view);
        if (letters && !s_hud && !s_dlg) {
            const int letter = letter_at_y(letters, y);
            select_music_letter(letter);
            s_letter_until = s_now + LETTER_BUBBLE_TIMEOUT;
            const int target = letters->y[letter];
            if (view->scroll != target) {
                view->scroll = target;
                view->focus_row = -1;
                mark_dirty();
            }
        } else select_music_letter(-1);
        return;
    }
    if (s_g.corner != CORNER_NONE) {
        resize_corner(x, y);
        if (s_g.moved) corner_gesture_set_radius(s_g.corner, s_g.corner_preview);
        s_g.corner = CORNER_NONE;
        mark_dirty();
        return;
    }
    if (s_anim.kind == SLIDE_TAB && s_slide.held) {
        const int delta = -(x - s_g.x0) * s_slide.direction;
        const bool flick = delta >= 26 && s_now - s_g.t0 <= 135;
        s_slide.held = false;
        s_slide.offset = sgl_clamp(delta, 0, SCR_W);
        s_slide.commit = delta >= 60 || flick;
        s_anim.t0 = s_now;
        mark_dirty();
        return;
    }
#endif

    if (s_g.sl >= 0) {
        const int slider = s_sl[s_g.sl].id;
        if (slider == SL_PG && s_seek_preview_ms >= 0) {
            apply_slider(s_g.sl, x, y);
            pl_seek_ms(s_seek_preview_ms);
            s_seek_preview_ms = -1;
        }
        s_g.sl = -1;
        if (slider != SL_VOL) mark_dirty();
        return;
    }
    if (s_g.modal) {
        /* the HUD / dialog swallows everything except its own taps */
        if (!s_g.moved && s_g.hit >= 0)
            do_action(s_hits[s_g.hit].act, s_hits[s_g.hit].a1, s_hits[s_g.hit].a2);
        return;
    }
    if (s_g.consumed) {
        s_g.consumed = false;
        mark_dirty();
        return;
    }
    if (!s_g.moved) {
        if (s_g.caught_inertia) {
            /* 刹停惯性后同步一次命中框，确保下一次点击坐标准确。 */
            if (top_view()->kind == V_HOME && s_home_scroll_ready) sync_home_hits();
            else mark_dirty();
            return;
        }
        if (s_g.hit >= 0) do_action(s_hits[s_g.hit].act, s_hits[s_g.hit].a1, s_hits[s_g.hit].a2);
        else if (top_view()->kind == V_NP) {
            if (M.ly) { M.ly = false; mark_dirty(); }
            else { M.c = !M.c; if (M.c) s_ctl_t0 = s_now; mark_dirty(); }
        }
        return;
    }
    if (s_g.vg) return;
    if (s_g.axis == 1 && s_g.hscrolled) {
        if (fabsf(s_g.vhscroll) > 0.08f) {
            s_hinertia = s_g.vhscroll;
            s_hscroll_remainder = 0.0f;
            s_hinertia_on = true;
        } else {
            mark_dirty();
        }
        return;
    }
    if (s_g.axis == 2 && s_g.scrollable) {
        if (fabsf(s_g.vscroll) > 0.08f) {
            s_inertia = s_g.vscroll;
            s_scroll_remainder = 0.0f;
            s_inertia_on = true;
        } else {
            /* 无惯性直接静止：同步命中框与当前位置对齐，主界面免整屏重画。 */
            if (top_view()->kind == V_HOME && s_home_scroll_ready) sync_home_hits();
            else mark_dirty();
        }
        return;
    }

    dx = x - s_g.x0;
    dy = y - s_g.y0;
    v = top_view();

    if (v->kind == V_NP) {
        if (M.ly) {
            if (dy > 70) { M.ly = false; mark_dirty(); }
        } else if (s_g.axis == 1) {
            if (abs(dx) > 60) {
#ifdef SGL_PLAYER_LOCAL_BACKEND
                if (receiving_audio()) bt_audio_remote(dx < 0 ? BT_AUDIO_NEXT : BT_AUDIO_PREVIOUS);
                else
#endif
                pl_next(dx < 0 ? 1 : -1);
                mark_dirty();
            }
        } else if (dy < -70) {
#ifdef SGL_PLAYER_LOCAL_BACKEND
            if (receiving_audio()) return;
#endif
            M.ly = true;
            mark_dirty();
        } else if (dy > 70) {
            back();
        }
        return;
    }
#ifndef SGL_PLAYER_LOCAL_BACKEND
    if (v->kind == V_MUSIC && s_g.axis == 1) {
        if (dx < -70) {
            M.tab = (M.tab + 1) % 3;
            v->scroll = 0;
            mark_dirty();
            return;
        }
        if (dx > 70 && M.tab > 0) {
            M.tab--;
            v->scroll = 0;
            mark_dirty();
            return;
        }
    }
#endif
    if (s_g.axis == 1 && dx > 90) back();
}

void app_input_cancel(void)
{
    if (!s_g.active && s_p_act == A_NONE && s_seek_preview_ms < 0) return;
    const int pressed = s_p_act;
    const bool home_press = top_view()->kind == V_HOME && pressed != A_NONE && !s_g.modal;
    s_g.active = false;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_g.letter_rail) {
        s_g.letter_rail = false;
        select_music_letter(-1);
        return;
    }
    s_g.corner = CORNER_NONE;
    if (s_anim.kind == SLIDE_TAB && s_slide.held) {
        s_anim.kind = 0;
        release_slide();
    }
#endif
    s_seek_preview_ms = -1;
    s_p_act = A_NONE;
    if (home_press) redraw_press(pressed);
    else mark_dirty();
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
void app_screen_off_corner(int corner)
{
    if (usb_mode_current() != USB_LOCAL) return;
    if (corner == CORNER_TOP_LEFT) do_action(A_PREV, 0, 0);
    else if (corner == CORNER_TOP_RIGHT) do_action(A_NEXT, 0, 0);
    else if (corner == CORNER_BOTTOM_LEFT) do_action(A_PP, 0, 0);
}
#endif

void app_show_volume(void)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (usb_mode_current() == USB_DAC) {
        usb_mode_info_t usb;
        usb_mode_info(&usb);
        if (usb.host_volume || top_view()->kind == V_USB_VOLUME) return;
    }
#endif
    s_hud_t0 = s_now;
    if (s_hud) {
        s_volume_dirty = true;
    } else {
        s_hud = true;
        mark_dirty();
    }
}

int app_playhead_position_ms(void)
{
    return s_seek_preview_ms >= 0 ? s_seek_preview_ms : pl_position_ms();
}

int app_lyric_position_ms(void)
{
    const int raw = app_playhead_position_ms();
    if (s_seek_preview_ms >= 0 || !pl_is_playing()) return raw;
    const uint32_t elapsed = s_now - s_lyr.smooth_at;
    int est = s_lyr.smooth_base_ms + (int)(elapsed > 250U ? 250U : elapsed);
    const int dur = pl_duration_ms();
    if (est < raw) est = raw;
    if (est > raw + 250) est = raw + 250;
    if (dur > 0 && est > dur) est = dur;
    return est;
}

bool app_lyric_anim(int *from_idx, int *to_idx, int *ease_q10)
{
    if (!s_lyr.active) return false;
    const uint32_t dt = s_now - s_lyr.t0;
    if (dt >= LYRIC_ANIM_MS) return false;
    const int t = (int)((dt << 10) / LYRIC_ANIM_MS);
    const int inv = 1024 - t;
    const int64_t inv3 = (int64_t)inv * inv * inv;
    if (from_idx) *from_idx = s_lyr.from;
    if (to_idx) *to_idx = s_lyr.to;
    /* cubic ease-out: 1 - (1 - t)^3 starts gliding immediately from frame 0 */
    if (ease_q10) *ease_q10 = 1024 - (int)((inv3 + (1LL << 19)) >> 20);
    return true;
}

void app_lyric_scroll_cached(int *pri_x, int *trans_x)
{
    if (pri_x) *pri_x = s_lyr.last_scroll_p > 0 ? s_lyr.last_scroll_p : 0;
    if (trans_x) *trans_x = s_lyr.last_scroll_t > 0 ? s_lyr.last_scroll_t : 0;
}

int app_lyric_scroll_x(const char *str, const sgl_font_t *font, int max_w,
                       int start_ms, int end_ms)
{
    if (str == NULL || str[0] == '\0' || font == NULL || max_w <= 0) return 0;
    const int text_w = ui_text_width(font, str, 0.0f);
    if (text_w <= max_w || end_ms <= start_ms) return 0;

    const int overflow = text_w - max_w;
    const int line_dur = end_ms - start_ms;
    const int sweep_dur = line_dur > 10 ? (line_dur * 9) / 10 : line_dur;
    const int elapsed = app_lyric_position_ms() - start_ms;
    if (elapsed <= 0 || sweep_dur <= 0) return 0;
    if (elapsed >= sweep_dur) return overflow;

    const int trigger_w = (max_w * 88) / 100;
    const int64_t sweep_px = ((int64_t)elapsed * text_w) / sweep_dur;
    if (sweep_px <= trigger_w) return 0;

    const int denom = text_w - trigger_w;
    if (denom <= 0) return overflow;
    int sx = (int)(((sweep_px - trigger_w) * overflow) / denom);
    if (sx < 0) sx = 0;
    if (sx > overflow) sx = overflow;
    return sx;
}

void app_input_wheel(int dy)
{
    view_t *v = top_view();
    int max;

    if (s_dlg || s_hud) return;
    max = v->content - (v->sc_bottom - v->sc_top);

    if (max <= 0) return;
    v->scroll += dy;
    if (v->scroll > max) v->scroll = max;
    if (v->scroll < 0) v->scroll = 0;
    mark_dirty_scroll();
}

/* --------------------------------------------------------------- clock ---- */
bool app_clock(int *hh, int *mm)
{
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);

    /* A device with no wall-clock source starts at the Unix epoch. */
    if (s_fixed_clock || t < 946684800 || lt == NULL) {
        *hh = 12;
        *mm = 47;
        return false;
    }
    *hh = lt->tm_hour;
    *mm = lt->tm_min;
    return true;
}

uint32_t app_anim_ms(void) { return s_now; }

int app_brightness(void) { return s_boot_screen ? 40 : M.brightness; }
uint32_t app_asset_bytes(void) { return assets_loaded_bytes(); }
bool app_render_interactive(void) { return s_anim.kind != 0 || s_g.active || s_inertia_on || s_hinertia_on; }
bool app_lyric_animating(void) { return s_lyr.active && top_view()->kind == V_NP && M.ly; }
bool app_frame_needs_cache(void)
{
    if (s_last_frame_mode == APP_FRAME_PARTIAL) {
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
        if (s_album_grid.frame.pixels) return false;
#endif
        if (s_hscroll_frame) return false;
        if (top_view()->kind == V_NP && M.ly) return false;
    }
    return true;
}
bool app_frame_vsync(void)
{
    return s_last_frame_mode == APP_FRAME_PARTIAL && !s_home_scroll_frame;
}
bool app_frame_bus_order(void)
{
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(SGL_PLAYER_FLASH_ASSETS)
    return s_anim.kind && s_slide.frame[0] && s_slide.frame[1] &&
           !s_hud && !s_dlg && !s_toast_on;
#else
    return false;
#endif
}
bool app_volume_visible(void) { return s_hud && !s_dlg && !s_boot_screen; }

bool app_frame_rgb888(void)
{
    if (s_boot_screen) return false;
    if (app_volume_visible()) return true;
    if (s_anim.kind) return false;
    const int view = top_view()->kind;
    return view == V_HOME || view == V_NP;
}

bool app_collecting_hits(void) { return s_reg; }
bool app_load_thumbnails(void)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    return s_reg && s_thumb_ready && !app_render_interactive();
#else
    return false;
#endif
}

/* ----------------------------------------------------------------- tick --- */
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
const uint8_t *app_album_grid_detail(int album, int x, int y, int top)
{
    if (s_reg && s_album_grid.count < SGL_ARRAY_SIZE(s_album_grid.visible)) {
        const unsigned i = s_album_grid.count++;
        s_album_grid.visible[i].album = album;
        s_album_grid.visible[i].area = (sgl_area_t){x, sgl_max(top, y),
            x + ALBUM_GRID_SIDE - 1, sgl_min(SCR_H, y + ALBUM_GRID_SIDE) - 1};
    }
    return s_album_grid.frame.album == album ? s_album_grid.frame.pixels : NULL;
}

static bool album_grid_upgrade(void)
{
    const view_t *v = top_view();
    const bool idle = v->kind == V_MUSIC && v->arg == PL_TRACKS_ALBUM && v->music_group < 0 &&
        s_thumb_ready && !app_render_interactive() && !s_hud && !s_dlg && !s_toast_on &&
        s_music_letter < 0 && !s_boot_screen && s_now - s_album_grid.full_at >= 120U;
    local_album_detail_t result;
    if (local_album_detail_take(&result)) {
        if (idle && result.pixels && result.generation == s_album_grid.generation) {
            for (unsigned i = 0; i < s_album_grid.count; ++i) {
                if (s_album_grid.visible[i].album != result.album) continue;
                s_album_grid.frame = result;
                sgl_dirty_area_push(&s_album_grid.visible[i].area);
                return true;
            }
        }
        heap_caps_free(result.pixels);
    }
    if (idle && s_album_grid.next < s_album_grid.count &&
        local_album_detail_request(s_album_grid.visible[s_album_grid.next].album, s_album_grid.generation))
        ++s_album_grid.next;
    return false;
}
#endif

static bool damage_progress(void)
{
    view_t *v = top_view();
    sgl_area_t a;

    if (s_dlg || s_hud) return false;

    if (v->kind == V_NP) {
        if (M.c && !M.ly) {
            a = (sgl_area_t){ 0, 396, SCR_W - 1, SCR_H - 1 };
        } else {
            a = (sgl_area_t){ 0, 420, SCR_W - 1, SCR_H - 1 };
        }
        sgl_dirty_area_push(&a);
        return true;
    }
    return false;
}

void app_tick(uint32_t dt_ms)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const bool was_interactive = app_render_interactive();
#endif
    s_now += dt_ms;

#ifdef SGL_PLAYER_LOCAL_BACKEND
    static uint32_t usb_sample_at;
    static usb_mode_info_t usb_previous;
    const int kind = top_view()->kind;
    if (kind >= V_USB && kind <= V_USB_DRIVER) {
        if (s_now - usb_sample_at >= 100) {
            usb_mode_info_t current;
            usb_mode_info(&current);
            if (current.switching || current.busy || (current.returning && !current.library_done) ||
                memcmp(&current, &usb_previous, sizeof(current)) != 0) mark_dirty();
            memcpy(&usb_previous, &current, sizeof(current));
            usb_sample_at = s_now;
        }
        if (kind == V_USB_CONFIRM && app_usb_hold_progress()) mark_dirty();
    }
#endif

    if (s_anim.kind) {
#ifdef SGL_PLAYER_LOCAL_BACKEND
        uint32_t duration = s_anim.kind == SLIDE_TAB ? SLIDE_SETTLE : SLIDE_PAGE;
        if (!s_slide.held && s_slide.captured && s_now - s_anim.t0 >= duration) {
            if (s_anim.kind == 2) pop_now();
            if (s_anim.kind == SLIDE_TAB && s_slide.commit) {
                *top_view() = s_slide.target_music;
                if (!top_view()->locate_current) M.tab = top_view()->arg;
            }
            s_anim.kind = 0;
            release_slide();
        }
        if (!s_slide.held) mark_dirty();
#else
        if (s_now - s_anim.t0 >= 280) {
            if (s_anim.kind == 2) pop_now();
            s_anim.kind = 0;
        }
        mark_dirty();
#endif
    }

    if (s_inertia_on) {
        view_t *v = top_view();
        int max = v->content - (v->sc_bottom - v->sc_top);
        float distance = s_scroll_remainder + s_inertia * (float)dt_ms;
        int step = (int)distance;
        int ns = v->scroll + step;

        s_scroll_remainder = distance - (float)step;
        if (ns > max) {
            ns = sgl_max(0, max);
#ifdef SGL_PLAYER_LOCAL_BACKEND
            if (v->kind != V_FILES || !local_file_state().more)
#endif
                s_inertia_on = false;
        }
        if (ns < 0) { ns = 0; s_inertia_on = false; }
        if (ns != v->scroll) {
            v->scroll = ns;
            mark_dirty_scroll();
        }
        s_inertia *= powf(0.95f, (float)dt_ms / 16.6f);
        if (fabsf(s_inertia) < 0.02f) s_inertia_on = false;
        /* 惯性停下时同步命中框；主界面仅更新内存命中表，免整屏重画。 */
        if (!s_inertia_on) {
            if (v->kind == V_HOME && s_home_scroll_ready) sync_home_hits();
            else mark_dirty();
        }
    }
    if (s_hinertia_on) {
        view_t *v = top_view();
        int max = v->hcontent - SCR_W;
        if (max < 0) max = 0;
        float distance = s_hscroll_remainder + s_hinertia * (float)dt_ms;
        int step = (int)distance;
        int ns = v->hscroll + step;

        s_hscroll_remainder = distance - (float)step;
        if (ns > max) { ns = max; s_hinertia_on = false; }
        if (ns < 0) { ns = 0; s_hinertia_on = false; }
        if (ns != v->hscroll) {
            v->hscroll = ns;
            mark_dirty_hscroll();
        }
        s_hinertia *= powf(0.94f, (float)dt_ms / 16.6f);
        if (fabsf(s_hinertia) < 0.02f) s_hinertia_on = false;
        if (!s_hinertia_on) mark_dirty();
    }

    if (s_g.active && s_g.lp_hit >= 0 && s_g.lp_hit < s_nhits && !s_g.moved && !s_g.lp_done &&
        s_now - s_g.t0 >= (s_hits[s_g.lp_hit].lp_act == A_USB_HOLD ? 1200U : 520U)) {
        hit_t *h = &s_hits[s_g.lp_hit];

        s_g.lp_done = true;
        s_g.consumed = true;
        s_p_act = A_NONE;
        do_action(h->lp_act, h->a1, h->a2);
    }

    if (M.c && (top_view()->kind != V_NP || (s_now - s_ctl_t0 > 3500 && !s_g.active))) {
        M.c = false;
        mark_dirty();
    }
    if (s_hud && s_now - s_hud_t0 > 2400 && !s_g.active) {
        s_hud = false;
        mark_dirty();
    }
    if (s_toast_on && s_now - s_toast_t0 > 1600) {
        s_toast_on = false;
        mark_dirty();
    }
    if (pl_tick((int)dt_ms)) mark_dirty();

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (s_music_letter >= 0 && (!view_letter_groups(top_view()) || s_hud || s_dlg ||
        (!s_g.letter_rail && (int32_t)(s_now - s_letter_until) >= 0))) select_music_letter(-1);
    if (!app_render_interactive()) {
        if (local_letter_index_enabled() && music_index_step()) {
            invalidate_music_frames();
            if (top_view()->kind == V_MUSIC) mark_dirty();
        }
        if (top_view()->kind == V_MUSIC_SEARCH && music_search_step()) mark_dirty();
    }
    if (!s_anim.kind) {
        view_t *v = top_view();
        if (v->kind == V_FILES) {
            const int visible_end = (v->scroll + v->sc_bottom - v->sc_top + FILE_ROW_HEIGHT - 1) /
                FILE_ROW_HEIGHT;
            local_file_prefetch(visible_end);
        } else {
            int i = s_sn - 1;
            while (i >= 0 && s_st[i].kind != V_FILES) --i;
            if (i < 0) local_file_close();
        }
    }
    if (!s_anim.kind && top_view()->kind == V_BT && receiving_audio()) {
        go_np();
        if (s_anim.kind == 1) {
            /* Replace the waiting page so Back returns to its caller. */
            s_st[s_sn - 2] = s_st[s_sn - 1];
            --s_sn;
            s_anim.kind = 0;
        }
        M.ly = M.c = false;
        mark_dirty();
    }
    if (was_interactive || app_render_interactive()) {
        s_thumb_idle_at = s_now;
        s_thumb_ready = false;
    } else if (!s_thumb_ready && s_now - s_thumb_idle_at >= 40) {
        s_thumb_ready = true;
        const int view = top_view()->kind;
        if (view == V_MUSIC || view == V_ALBUM || view == V_ARTIST || view == V_MUSIC_SEARCH) mark_dirty();
    }
    {
        const uint32_t rev = local_thumbnail_revision();
        if (rev != s_seen_thumb_rev) {
            s_seen_thumb_rev = rev;
            if (s_g.hscrolled || s_hinertia_on) {
                mark_dirty_hscroll();
            } else if (!app_render_interactive()) {
                mark_dirty();
            }
        }
    }
#endif

    const int raw_pos = app_playhead_position_ms();
    if (raw_pos != s_lyr.smooth_base_ms || !pl_is_playing() || s_seek_preview_ms >= 0) {
        s_lyr.smooth_base_ms = raw_pos;
        s_lyr.smooth_at = s_now;
    }
}

/* ------------------------------------------------------- 滚动的平移路径 ---
 * 一次拖动只改变列表的滚动位置，其它像素（状态栏、tab、底栏）都没变。
 * 所以把视口做成环形缓存：平移只是改偏移，再把新露出的那一条补画进去，
 * 最后把整屏搬给面板。整屏搬运的 DMA 与 CPU 是重叠的，帧时间由 30 ms
 * 掉到 DMA 的下限附近。 */
#if defined(ESP_PLATFORM)
/* 一帧平移超过这么多像素就退回整屏重画。补画代价随 |dy| 线性增长
 * （每行 460px ≈ 60 µs），220 行约 13 ms，仍明显低于整屏重画的 28~40 ms，
 * 所以门槛要放宽，否则快速惯性会一帧一帧地掉进慢路径。 */
enum { SHIFT_LIMIT = 220 };

/* 在内部 SRAM 临时条带里画完新露出的行，再原地翻转成总线序顺序写入 PSRAM 环，
 * 避免 SGL 抗锯齿混合直接对 PSRAM 逐像素读改写，且零额外 SRAM 分配。 */
static void paint_into_view(sgl_area_t *area)
{
    int max_rows = 0;
    sgl_color_t *buf = panel_scratch_buf(&max_rows);
    int y = area->y1;

    if (buf == NULL || max_rows <= 0) return;
    while (y <= area->y2) {
        int run = area->y2 - y + 1;
        if (run > max_rows) run = max_rows;
        sgl_area_t slice = {0, (int16_t)y, SCR_W - 1, (int16_t)(y + run - 1)};
        sgl_surf_t surf = {
            .x1 = 0,
            .y1 = (int16_t)y,
            .x2 = SCR_W - 1,
            .y2 = (int16_t)(y + run - 1),
            .buffer = buf,
            .size = (uint32_t)(SCR_W * run),
            .w = SCR_W,
            .h = (uint16_t)run,
            .dirty = &slice,
        };

        painter(&surf, &slice, NULL);
        panel_view_store_rows(y, run, buf);
        y += run;
    }
}

static void paint_into_band(int y1, int y2)
{
    int max_rows = 0;
    sgl_color_t *buf = panel_scratch_buf(&max_rows);
    int y = y1;

    if (buf == NULL || max_rows <= 0) return;
    s_shift_painting = true;
    while (y <= y2) {
        int run = y2 - y + 1;
        if (run > max_rows) run = max_rows;
        sgl_area_t slice = {0, (int16_t)y, SCR_W - 1, (int16_t)(y + run - 1)};
        sgl_surf_t surf = {
            .x1 = 0,
            .y1 = (int16_t)y,
            .x2 = SCR_W - 1,
            .y2 = (int16_t)(y + run - 1),
            .buffer = buf,
            .size = (uint32_t)(SCR_W * run),
            .w = SCR_W,
            .h = (uint16_t)run,
            .dirty = &slice,
        };

        painter(&surf, &slice, NULL);
        panel_band_store_rows(y, run, buf);
        y += run;
    }
    s_shift_painting = false;
}

static bool app_try_shift(void)
{
    view_t *v = top_view();
    const int view_h = v->sc_bottom - v->sc_top;
    int dy;

    if (!s_shift_valid || s_shift_view != (const void *)v || s_shift_depth != s_sn) return false;
    if (s_anim.kind || s_boot_screen || s_hud || s_dlg || s_toast_on) return false;
    if (view_h <= 0 || v->content <= view_h) return false;
    if (v->scroll < 0 || v->scroll > v->content - view_h) return false;
    if (!panel_view_matches(v->sc_top, v->sc_bottom)) return false;

    dy = v->scroll - s_shift_scroll;
    if (dy == 0 || dy > SHIFT_LIMIT || dy < -SHIFT_LIMIT) return false;
    if (dy >= view_h || -dy >= view_h) return false;

    const int target = v->scroll;

    s_shift_painting = true;
    panel_view_scroll(dy);
    if (dy > 0) {
        sgl_area_t band = {0, (int16_t)(v->sc_bottom - dy), SCR_W - 1,
                           (int16_t)(v->sc_bottom - 1)};
        paint_into_view(&band);
    } else {
        sgl_area_t band = {0, (int16_t)v->sc_top, SCR_W - 1,
                           (int16_t)(v->sc_top - dy - 1)};
        paint_into_view(&band);
    }
    /* 滚动条不在这里补画：它由面板在条带落地前合成（见 app_scrollbar_rect），
     * 因此缓存里永远没有滚动条像素，平移不可能把旧拇指拖成残影。 */
    s_shift_painting = false;

    if (v->scroll != target) {
        /* 画家在补画时夹了滚动位置：缓存已经错位，退回整屏重画并重建缓存。 */
        panel_view_invalidate();
        s_shift_valid = false;
        s_dirty = true;
        s_shift_ok = false;
        return false;
    }
    panel_view_blit();
    s_shift_scroll = v->scroll;
    return true;
}
#else
static bool app_try_shift(void) { return false; }
#endif

/* --------------------------------------------------------------- 滚动条 ---
 * 滚动条在屏幕上的位置只由 scroll 决定，和被平移的视口缓存无关。
 * 让画家把它画进缓存，就等于让它跟着内容一起被平移，必然留下残影；
 * 所以改由面板在把条带发给屏幕之前合成，缓存里从不出现滚动条。 */
bool app_scrollbar_owned(void)
{
#if defined(ESP_PLATFORM)
    return true;
#else
    return false;   /* 桌面模拟没有面板合成，仍由画家自己画 */
#endif
}

static bool view_scrollbar_rect(const view_t *v, int *x, int *y, int *w, int *h, sgl_color_t *color)
{
    const int view_h = v->sc_bottom - v->sc_top;
    int extent = v->content, scroll = v->scroll;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const music_index_groups_t *groups = view_letter_groups(v);
    if (groups) {
        // Ignore the final alignment space when drawing the scroll thumb.
        extent = groups->y[MUSIC_INDEX_GROUPS];
        scroll = sgl_min(scroll, sgl_max(0, extent - view_h));
    }
#endif
    int bar_h, bar_y;

    if (view_h <= 0 || extent <= view_h + 2) return false;
    bar_h = view_h * view_h / extent;
    if (bar_h < 12) bar_h = 12;
    bar_y = v->sc_top + (int)((long long)scroll * view_h / extent);
    if (bar_y >= v->sc_bottom) bar_y = v->sc_bottom - 1;
    if (bar_y + bar_h > v->sc_bottom) bar_h = v->sc_bottom - bar_y;
    if (bar_h <= 0) return false;

    *x = UI_SBAR_X;
    *y = bar_y;
    *w = UI_SBAR_W;
    *h = bar_h;
    *color = ui_accent();
    return true;
}

bool app_scrollbar_rect(int *x, int *y, int *w, int *h, sgl_color_t *color)
{
    if (s_anim.kind || s_boot_screen || s_hud || s_dlg) return false;
    const view_t *v = top_view();
    if (v->kind == V_HOME || v->kind == V_USB_OPTIONS) return false;
    return view_scrollbar_rect(v, x, y, w, h, color);
}

static void warm_next_lyric_step(int cur, int count)
{
    if (cur < 0 || cur + 1 >= count) return;
    if (s_lyr.warm_cur != cur) {
        s_lyr.warm_cur = cur;
        s_lyr.warm_stage = 0;
        s_lyr.warm_off = 0;
    }
    /* Stage 0: next line primary at active size (36 bilingual / 48 single)
     * Stage 1: next line translation at 24
     * Stage 2: cur+2 at 32
     * Stage 3: cur+3 at 24 */
    while (s_lyr.warm_stage < 4) {
        const char *text = NULL;
        const sgl_font_t *font = NULL;
        if (s_lyr.warm_stage == 0) {
            const int ni = cur + 1;
            const char *tr = pl_lyric_trans(ni);
            text = pl_lyric_line(ni);
            font = ui_font((tr != NULL && tr[0] != '\0') ? 36 : 48);
        } else if (s_lyr.warm_stage == 1) {
            text = pl_lyric_trans(cur + 1);
            font = ui_font(24);
        } else if (s_lyr.warm_stage == 2 && cur + 2 < count) {
            text = pl_lyric_line(cur + 2);
            font = ui_font(32);
        } else if (s_lyr.warm_stage == 3 && cur + 3 < count) {
            text = pl_lyric_line(cur + 3);
            font = ui_font(24);
        }
        if (text == NULL || text[0] == '\0' || font == NULL) {
            s_lyr.warm_stage++;
            s_lyr.warm_off = 0;
            continue;
        }
        const int next_off = ui_text_warm_step(font, text, s_lyr.warm_off, 3);
        if (next_off < 0) {
            s_lyr.warm_stage++;
            s_lyr.warm_off = 0;
        } else {
            s_lyr.warm_off = next_off;
        }
        break;
    }
}

static bool update_lyric_damage(bool allow_partial)
{
    const bool in_lyr = (top_view()->kind == V_NP && M.ly);
    const trk_t *ct = cur_trk();
    const int trk = ct ? ct->id : -1;
    const int count = pl_lyric_count();
    const int cur = pl_lyric_index();

    if (!in_lyr) {
#if defined(ESP_PLATFORM)
        if (s_lyr.was_open) panel_lyric_backdrop_invalidate();
#endif
        s_lyr.last_track = trk;
        s_lyr.last_count = count;
        s_lyr.was_open = false;
        s_last_lyric = cur;
        s_lyr.active = false;
        s_lyr.last_scroll_p = 0;
        s_lyr.last_scroll_t = 0;
        s_lyr.warm_cur = -2;
        return false;
    }

    const bool content_changed = !s_lyr.was_open || trk != s_lyr.last_track || count != s_lyr.last_count;
    bool changed = content_changed;
    if (content_changed) {
        s_lyr.last_track = trk;
        s_lyr.last_count = count;
        s_lyr.was_open = true;
        s_last_lyric = cur;
        s_lyr.active = false;
        s_lyr.last_scroll_p = 0;
        s_lyr.last_scroll_t = 0;
        s_lyr.warm_cur = -2;
    } else if (cur != s_last_lyric) {
        const int prev = s_last_lyric;
        s_last_lyric = cur;
        s_lyr.last_scroll_p = 0;
        s_lyr.last_scroll_t = 0;
        s_lyr.warm_cur = -2;
        if (cur >= 0 && (cur - prev == 1 || prev - cur == 1)) {
            s_lyr.active = true;
            s_lyr.from = prev;
            s_lyr.to = cur;
            s_lyr.t0 = s_now;
        } else {
            s_lyr.active = false;
        }
        changed = true;
    }

    const bool rolling = s_lyr.active;
    if (s_lyr.active) {
        changed = true;
        if (s_now - s_lyr.t0 >= LYRIC_ANIM_MS) s_lyr.active = false;
    }

    if (s_anim.kind || s_boot_screen) return false;
    if (!allow_partial || (!s_hud && !s_dlg && content_changed)) {
        pg_lyric_damage(true);
        if (allow_partial) sgl_obj_set_dirty(s_canvas);
        return allow_partial;
    }
    if (s_hud || s_dlg) return false;

    if (!rolling && cur >= 0) {
        const char *pri = pl_lyric_line(cur);
        const char *tr = pl_lyric_trans(cur);
        const bool bilingual = (tr != NULL && tr[0] != '\0');
        int start_ms = 0, end_ms = 0;
        if (pri != NULL && pl_lyric_timing(cur, &start_ms, &end_ms)) {
            const int sp = app_lyric_scroll_x(pri, ui_font(bilingual ? 36 : 48),
                                              404, start_ms, end_ms);
            const int st = bilingual ? app_lyric_scroll_x(tr, ui_font(24),
                                                          404, start_ms, end_ms) : 0;
            if (sp != s_lyr.last_scroll_p || st != s_lyr.last_scroll_t) {
                s_lyr.last_scroll_p = sp;
                s_lyr.last_scroll_t = st;
                changed = true;
            }
        }
        if (!changed) warm_next_lyric_step(cur, count);
    }
    return changed && pg_lyric_damage(false);
}

#if defined(ESP_PLATFORM)
static bool damage_volume(void)
{
    if (s_dirty || s_hscroll_dirty || s_anim.kind || s_toast_on ||
        sgl_system.fbdev.update_flag || sgl_system.fbdev.dirty_num ||
        !panel_volume_backdrop_ready()) return false;

    sgl_area_t value = volume_value_area;
    sgl_dirty_area_push(&value);

    const int first = VOL_MAX - sgl_max(s_volume_shown, M.volume);
    const int last = VOL_MAX - sgl_min(s_volume_shown, M.volume) - 1;
    sgl_area_t bars = volume_bars_area;
    bars.y1 = VOLUME_BAR_Y + first * VOLUME_BAR_PITCH;
    bars.y2 = VOLUME_BAR_Y + last * VOLUME_BAR_PITCH + VOLUME_BAR_H - 1;
    sgl_dirty_area_push(&bars);

    /* The matching small volume readout is still visible through the mask. */
    sgl_area_t status = {320, 0, SCR_W - 1, 29};
    sgl_dirty_area_push(&status);
    return true;
}
#endif

static int app_try_home_scroll(void)
{
    const view_t *v = top_view();
    if (!s_home_scroll_ready || v->kind != V_HOME) return -1;
#if defined(ESP_PLATFORM)
    if (!panel_home_backdrop_ready()) return -1;
#endif
    if (s_anim.kind || s_boot_screen || s_hud || s_dlg || s_toast_on) return -1;
    const int view_h = v->sc_bottom - v->sc_top;
    if (view_h <= 0 || v->content <= view_h) return -1;
    if (v->scroll == s_home_shown_scroll && s_p_act == s_home_shown_press) return 0;
    if (!pg_home_damage(s_home_shown_scroll, v->scroll, s_home_shown_press, s_p_act,
                        s_home_shown_playing || pl_is_playing())) {
        return 0;
    }
    s_home_scroll_frame = true;
    return 1;
}

int app_refresh(void)
{
    s_volume_partial = false;
    s_home_scroll_frame = false;
    if (s_canvas == NULL) {
        s_last_frame_mode = APP_FRAME_NONE;
        return APP_FRAME_NONE;
    }

#ifdef SGL_PLAYER_LOCAL_BACKEND
    prepare_slide();
    warm_music_frames();
#endif
    if (s_volume_dirty) {
        s_volume_dirty = false;
        if (app_volume_visible() && s_volume_shown != M.volume) {
#if defined(ESP_PLATFORM)
            if (damage_volume()) {
                s_volume_partial = true;
                s_last_frame_mode = APP_FRAME_PARTIAL;
                return APP_FRAME_PARTIAL;
            }
#endif
            mark_dirty();
        }
    }

    if (s_dirty) {
#ifdef SGL_PLAYER_LOCAL_BACKEND
        s_letter_dirty = 0;
        s_letter_bubble_dirty = false;
#endif
        update_lyric_damage(false);
        s_dirty = false;
        s_home_press_dirty = false;
        s_seek_dirty = false;
        s_hscroll_dirty = false;
        s_hscroll_frame = false;
        s_bars_at = s_now;
        if (s_shift_ok && app_try_shift()) {
            s_last_sec = pl_position_ms() / 1000;
            s_shift_ok = true;
            s_last_frame_mode = APP_FRAME_SHIFTED;
            return APP_FRAME_SHIFTED;
        }
        if (s_shift_ok) {
            const int home_scroll = app_try_home_scroll();
            if (home_scroll >= 0) {
                s_last_sec = pl_position_ms() / 1000;
                s_shift_ok = true;
                s_last_frame_mode = home_scroll ? APP_FRAME_PARTIAL : APP_FRAME_NONE;
                return s_last_frame_mode;
            }
        }
        s_shift_valid = false;
#if defined(ESP_PLATFORM)
        if (s_anim.kind) panel_view_invalidate();
        else panel_view_begin_full();
#endif
        sgl_obj_set_dirty(s_canvas);
        s_last_sec = pl_position_ms() / 1000;
        s_shift_ok = true;
        s_last_frame_mode = APP_FRAME_FULL;
        return APP_FRAME_FULL;
    }
    s_shift_ok = true;
    if (s_hscroll_dirty) {
        view_t *v = top_view();
        s_hscroll_dirty = false;
        if (v->h_bot > v->h_top && !s_dlg && !s_hud && !s_anim.kind) {
            int y1 = v->h_top & ~1;
            int y2 = ((v->h_bot + 1) & ~1) - 1;
            if (y1 < 0) y1 = 0;
            if (y2 >= SCR_H) y2 = SCR_H - 1;
            if (y2 >= y1) {
#if defined(ESP_PLATFORM)
                if (panel_band_ready()) {
                    /* 先在离屏把整个专辑条带画完并翻成总线序，再等新 TE 上升沿一口气纯 DMA 发完（3.7 ms）。 */
                    paint_into_band(y1, y2);
                    s_hscroll_frame = true;
                    s_last_frame_mode = APP_FRAME_PARTIAL;
                    panel_band_blit(y1, y2);
                    return APP_FRAME_SHIFTED;
                }
#endif
                sgl_area_t a = { 0, (int16_t)y1, SCR_W - 1, (int16_t)y2 };
                sgl_dirty_area_push(&a);
                s_hscroll_frame = true;
                s_last_frame_mode = APP_FRAME_PARTIAL;
                return APP_FRAME_PARTIAL;
            }
        }
    }
    s_hscroll_frame = false;
    {
        bool partial = update_lyric_damage(true);
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
        partial |= album_grid_upgrade();
#endif
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (s_letter_bubble_dirty) {
            s_letter_bubble_dirty = false;
            sgl_area_t bubble = {LETTER_BUBBLE_X, LETTER_BUBBLE_Y,
                LETTER_BUBBLE_X + LETTER_BUBBLE_SIZE - 1, LETTER_BUBBLE_Y + LETTER_BUBBLE_SIZE - 1};
            sgl_dirty_area_push(&bubble);
            partial = true;
        }
        while (s_letter_dirty) {
            const int group = __builtin_ctz(s_letter_dirty);
            s_letter_dirty &= s_letter_dirty - 1;
            if (!view_letter_groups(top_view())) continue;
            const int y = rail_letter_center(group);
            sgl_area_t rail = {430, (int16_t)((y - 12) & ~1), 453,
                               (int16_t)(((y + 14) & ~1) - 1)};
            sgl_dirty_area_push(&rail);
            partial = true;
        }
#endif
        if (s_home_press_dirty) {
            s_home_press_dirty = false;
            partial = true;
        }
        if (s_seek_dirty) {
            s_seek_dirty = false;
            partial |= damage_progress();
        }
        if (pl_is_playing() && !s_anim.kind) {
            int sec = pl_position_ms() / 1000;

            if (sec != s_last_sec) {
                s_last_sec = sec;
                if (damage_progress()) partial = true;
            }
            view_t *v = top_view();
            if (!s_dlg && !s_hud && !s_g.active && !s_inertia_on && !s_hinertia_on &&
                v->bars_bot > v->bars_top && s_now - s_bars_at >= 33U) {
                int y1 = v->bars_top & ~1;
                int y2 = ((v->bars_bot + 1) & ~1) - 1;
                if (y1 < 0) y1 = 0;
                if (y2 >= SCR_H) y2 = SCR_H - 1;
                if (y2 >= y1) {
                    sgl_area_t a = { 0, (int16_t)y1, SCR_W - 1, (int16_t)y2 };
                    sgl_dirty_area_push(&a);
                    s_bars_at = s_now;
                    partial = true;
                }
            }
        }
        if (partial) {
            s_last_frame_mode = APP_FRAME_PARTIAL;
            return APP_FRAME_PARTIAL;
        }
    }
    s_last_frame_mode = APP_FRAME_NONE;
    return APP_FRAME_NONE;
}

/* 一帧落地：仅在整屏非动画帧后原地提交视口环，零内存拷贝。 */
void app_frame_committed(void)
{
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
    heap_caps_free(s_album_grid.frame.pixels);
    s_album_grid.frame.pixels = NULL;
#endif
    if (s_last_frame_mode == APP_FRAME_NONE) return;

    if (s_volume_partial) s_volume_shown = M.volume;
    view_t *v = top_view();
    if (s_anim.kind || s_boot_screen || s_hud || s_dlg || s_toast_on) {
        s_home_scroll_ready = false;
    } else if (v->kind == V_HOME) {
        if (s_last_frame_mode == APP_FRAME_FULL) s_home_scroll_ready = true;
        if (s_home_scroll_ready) {
            s_home_shown_scroll = v->scroll;
            s_home_shown_press = s_p_act;
            s_home_shown_playing = pl_is_playing();
        }
    } else {
        s_home_scroll_ready = false;
    }
    if (s_anim.kind || s_boot_screen || s_hud || s_dlg || s_toast_on || app_frame_rgb888()) {
        s_shift_valid = false;
#if defined(ESP_PLATFORM)
        panel_view_invalidate();
#endif
        return;
    }
    if (s_last_frame_mode == APP_FRAME_FULL) {
        s_shift_view = (const void *)v;
        s_shift_depth = s_sn;
        s_shift_scroll = v->scroll;
        s_shift_valid = true;
#if defined(ESP_PLATFORM)
        if (v->sc_bottom > v->sc_top) {
            panel_view_commit(v->sc_top, v->sc_bottom);
        } else {
            panel_view_invalidate();
        }
#endif
    } else if (s_last_frame_mode == APP_FRAME_SHIFTED) {
        s_shift_scroll = v->scroll;
    }
}

void app_force_full(void)
{
    update_lyric_damage(false);
    s_dirty = false;
    s_home_press_dirty = false;
    s_home_scroll_ready = false;
    s_home_scroll_frame = false;
    s_home_shown_scroll = 0;
    s_home_shown_press = A_NONE;
    s_home_shown_playing = false;
    s_seek_dirty = false;
    s_volume_dirty = false;
    s_volume_partial = false;
    s_hscroll_dirty = false;
    s_hscroll_frame = false;
    s_shift_ok = false;
    s_shift_valid = false;
    s_last_frame_mode = APP_FRAME_FULL;
#if defined(ESP_PLATFORM)
    panel_view_begin_full();
#endif
    sgl_obj_set_dirty(s_canvas);
}

void app_set_boot_screen(bool shown)
{
    s_boot_screen = shown;
    app_force_full();
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
void app_set_usb_root(void)
{
    s_st[1] = (view_t){.kind = V_USB};
    s_sn = 2;
    mark_dirty();
}

unsigned app_usb_hold_progress(void)
{
    if (!s_g.active || s_g.moved || s_g.lp_done || s_g.lp_hit < 0) return 0;
    return sgl_min((s_now - s_g.t0) * 100U / 1200U, 100U);
}
#endif

/* ----------------------------------------------------------------- init --- */
sgl_obj_t *app_init(void)
{
    s_canvas = sgl_canvas_create(NULL);
    if (s_canvas == NULL) return NULL;

    sgl_obj_set_pos(s_canvas, 0, 0);
    sgl_obj_set_size(s_canvas, SCR_W, SCR_H);
    sgl_canvas_set_painter_cb(s_canvas, painter);

    memset(s_st, 0, sizeof(s_st));
    s_st[0].kind = V_HOME;
    s_sn = 1;
    s_anim.kind = 0;
    s_now = 0;
    s_dirty = true;
    s_home_press_dirty = s_home_scroll_ready = s_home_scroll_frame = s_seek_dirty = false;
    s_home_shown_scroll = 0;
    s_home_shown_press = A_NONE;
    s_home_shown_playing = false;
    s_volume_dirty = s_volume_partial = false;
    s_hscroll_dirty = false;
    s_hscroll_frame = false;
    s_bars_at = 0;
    s_last_sec = -1;
    s_last_lyric = -1;
    memset(&s_lyr, 0, sizeof(s_lyr));
    s_lyr.last_track = -1;
    s_lyr.last_count = -1;
    s_lyr.warm_cur = -2;
    s_fixed_clock = false;

    return s_canvas;
}

/* ------------------------------------------------------------ debug states */
int app_view_kind(void) { return top_view()->kind; }
int app_stack_depth(void) { return s_sn; }
int app_view_scroll(void) { return top_view()->scroll; }
int app_ui_flags(void)
{
    return (M.c ? 1 : 0) | (M.ly ? 2 : 0) | (s_hud ? 4 : 0) | (s_dlg ? 8 : 0);
}

/* Reproduce the 15 static reference pages (tools/ref_pages.py) so the build can
 * be diffed against them with --ref=NN.  This is tooling, not product code. */
#ifndef SGL_PLAYER_FLASH_ASSETS
void app_debug_state(int which)
{
    s_fixed_clock = true;
    pl_debug_set_state(84000, true);
    M.c = false;
    M.ly = false;
    s_hud = false;
    s_dlg = false;
    s_sn = 1;
    s_st[0].kind = V_HOME;
    s_st[0].scroll = 0;
    s_anim.kind = 0;
    M.tab = 0;
    M.path_n = 0;
    fs_clear_select();

    switch (which) {
    case 1:
        break;
    case 2:
        push_kind(V_NP, 0, NULL);
        s_anim.kind = 0;
        break;
    case 3:
        push_kind(V_NP, 0, NULL);
        s_anim.kind = 0;
        M.c = true;
        break;
    case 4:
        push_kind(V_NP, 0, NULL);
        s_anim.kind = 0;
        s_hud = true;
        break;
    case 5:
        push_kind(V_NP, 0, NULL);
        s_anim.kind = 0;
        M.ly = true;
        break;
    case 6:
        push_kind(V_MUSIC, 0, NULL);
        s_anim.kind = 0;
        break;
    case 7:
        push_kind(V_MUSIC, 1, NULL);
        s_anim.kind = 0;
        M.tab = 1;
        break;
    case 8:
        push_kind(V_MUSIC, 2, NULL);
        s_anim.kind = 0;
        M.tab = 2;
        break;
    case 9:
        push_kind(V_ALBUM, 0, NULL);
        s_anim.kind = 0;
        break;
    case 10:
        push_kind(V_ARTIST, 0, "neon harbor");
        s_anim.kind = 0;
        break;
    case 11:
#ifdef SGL_PLAYER_LOCAL_BACKEND
        fs_home();
#endif
        push_kind(V_FILES, 0, NULL);
        s_anim.kind = 0;
        break;
    case 12:
    case 13: {
#ifdef SGL_PLAYER_LOCAL_BACKEND
        fs_home();
        push_kind(V_FILES, 0, NULL);
        s_anim.kind = 0;
#else
        fsnode *music = fs_root()->kids[0];
        fsnode *nh = music->kids[0];

        fs_enter(music);
        fs_enter(nh);
        fs_enter(nh->kids[0]);
        push_kind(V_FILES, 0, NULL);
        s_anim.kind = 0;
        fs_toggle_select(fs_cur()->kids[0]);
        fs_toggle_select(fs_cur()->kids[2]);
        if (which == 13) {
            s_dlg = true;
            s_dlg_items = 2;
        }
#endif
        break;
    }
    case 14:
        push_kind(V_EQ, 0, NULL);
        s_anim.kind = 0;
        break;
    case 15:
        push_kind(V_SETTINGS, 0, NULL);
        s_anim.kind = 0;
        break;
    default:
        break;
    }
    mark_dirty();
}

void app_key(int key)
{
    switch (key) {
    case ' ': pl_toggle(); mark_dirty(); break;
    case 'n': pl_next(1); mark_dirty(); break;
    case 'p': pl_prev_or_restart(); mark_dirty(); break;
    case 'c': M.c = !M.c; if (M.c) s_ctl_t0 = s_now; mark_dirty(); break;
    case 'l': M.ly = !M.ly; mark_dirty(); break;
    case 'v': s_hud = true; s_hud_t0 = s_now; mark_dirty(); break;
    case 'h': back(); break;
    case '1': push_kind(V_HOME, 0, NULL); break;
    default: break;
    }
}
#endif




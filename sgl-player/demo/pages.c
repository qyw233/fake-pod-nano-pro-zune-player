/*
 * pages.c - painters for the eight views.
 *
 * Every painter draws the whole 460x460 page for the current model state and
 * registers its tap targets with hit_add()/slider_add().  Geometry follows the
 * design's CSS one-to-one; comments name the rule each block comes from.
 */
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "album_layout.h"
#include "assets.h"
#include "model.h"
#if defined(SGL_PLAYER_LOCAL_BACKEND)
#include "bluetooth_audio.h"
#include "local_player.h"
#include "music_index.h"
#include "music_ui_fonts.h"
#elif defined(SGL_PLAYER_LIVE_BACKEND)
#include "sgl_frontend.h"
#endif
#include "ui.h"
#include "ui_rgb888.h"
#if defined(ESP_PLATFORM)
#include "panel.h"
#endif

#define BLACK sgl_rgb(0, 0, 0)
#define TRACKLINE sgl_rgb(120, 120, 120)   /* white 25% over a dark cover */

static const sgl_font_t *F(int size) { return ui_font(size); }
static void toggle(sgl_surf_t *s, sgl_area_t *a, int x, int y, bool on);

/* ------------------------------------------------------------------ bits */
static void scrollbar(sgl_surf_t *s, sgl_area_t *a, int top, int bottom,
                      int content, int scroll)
{
    int H = bottom - top, h, y;

    if (app_scrollbar_owned()) return;   /* 由面板统一合成，画家不画 */
    if (H <= 0 || content <= H + 2) return;
    h = H * H / content;
    if (h < 12) h = 12;
    y = top + (int)((long long)scroll * H / content);
    ui_fill(s, a, UI_SBAR_X, y, UI_SBAR_W, h, ui_accent());
}

static void paint_status_bar(sgl_surf_t *s, sgl_area_t *a, bool indexed_music)
{
    char clk[8], vol[4];
    int hh = 12, mm = 47;
    const sgl_font_t *face = F(16);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (indexed_music) {
        if (a->y1 >= 30) return;
        face = &music_font16;
    }
#else
    (void)indexed_music;
#endif

#ifdef SGL_PLAYER_LIVE_BACKEND
    char battery[5];
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const int percent = local_battery_percent();
#else
    const int percent = sgl_battery_percent();
#endif
    const char *pct = battery;
    if (percent >= 0 && percent <= 100) snprintf(battery, sizeof(battery), "%d%%", percent);
    else strcpy(battery, "--%");
    if (app_clock(&hh, &mm)) snprintf(clk, sizeof(clk), "%02d:%02d", hh, mm);
    else strcpy(clk, "--:--");
#else
    const char *pct = "87%";
    app_clock(&hh, &mm);
    snprintf(clk, sizeof(clk), "%02d:%02d", hh, mm);
#endif
    snprintf(vol, sizeof(vol), "%d", M.volume);

    ui_text(s, a, 20, 7, 20, face, C_STATUS, clk, 0.0f);

    int pctw = ui_text_width(face, pct, 0.0f);
    int vx = 440 - pctw;
    ui_text(s, a, vx, 7, 20, face, C_STATUS, pct, 0.0f);

    int volw = ui_text_width(face, vol, 0.0f);
    int nx = vx - 14 - volw;
    ui_text(s, a, nx, 7, 20, face, C_STATUS, vol, 0.0f);

    int ix = nx - 5 - 16;
    ui_icon_speaker(s, a, ix, 10, 16, C_STATUS);

    hit_add(A_VOL, 0, 0, ix - 8, 0, 440 - ix + 10, 30);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (indexed_music) {
        bt_audio_info_t bt;
        bt_audio_info(&bt);
        const bool connected = bt.state == BT_AUDIO_CONNECTED || bt.state == BT_AUDIO_STREAMING;
        const int bx = ix - 32;
        ui_icon_bluetooth(s, a, bx, 9, 16, false, connected ? ui_accent() : C_GRAY);
        hit_add(A_GO_BT_SETTINGS, 0, 0, bx - 4, 0, 24, 30);
        if (connected && bt.device[0]) {
            char device[60];
            snprintf(device, sizeof(device), bt.mode == BT_AUDIO_SEND ? "→ %s" : "%s", bt.device);
            ui_clip(105, 0, 200, 29);
            ui_text_center(s, a, SCR_W / 2, 8, 20, &music_font14, ui_accent(), device, 0);
            ui_clip_off();
        }
    }
#endif
}

static void status_bar(sgl_surf_t *s, sgl_area_t *a)
{
    paint_status_bar(s, a, false);
}

/* chevron + title; returns the right edge of the title */
static int header(sgl_surf_t *s, sgl_area_t *a, const char *title)
{
    int w;

    ui_icon_chevron(s, a, 22, 40, 14, 28, C_WHITE);
    ui_text(s, a, 56, 26, 56, F(46), C_WHITE, title, -1.5f);
    w = 56 + ui_text_width(F(46), title, -1.5f);
    hit_add(A_BACK, 0, 0, 0, 22, w + 12, 66);
    return w;
}

enum { TIME_TEXT_SIZE = sizeof("35791394:07") }; /* INT32_MAX seconds */

static void fmt_mmss(char out[static TIME_TEXT_SIZE], int seconds)
{
    if (seconds < 0) seconds = 0;
    snprintf(out, TIME_TEXT_SIZE, "%d:%02d", seconds / 60, seconds % 60);
}

#ifndef SGL_PLAYER_LOCAL_BACKEND
static const sgl_pixmap_t *track_cover(int id)
{
    return id >= 0 && id < ASSET_HOME_0 - ASSET_THUMB_0
        ? asset_use(ASSET_THUMB_0 + id) : NULL;
}

static const sgl_pixmap_t *album_cover(const album_t *album, bool full)
{
    if (album == NULL || album->cover < 0 || album->cover >= ASSET_CV200_0 - ASSET_CV460_0)
        return NULL;
    return asset_use((full ? ASSET_CV460_0 : ASSET_CV200_0) + album->cover);
}
#endif

static void draw_cover(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size,
                       const sgl_pixmap_t *cover)
{
    if (cover != NULL) {
        ui_blit(s, a, x, y, size, size, cover);
    } else {
        ui_fill_rgb(s, a, x, y, size, size, 0x1b1b1b, 255);
        ui_icon_note(s, a, x + size / 4, y + size / 4, size / 2, ui_accent());
    }
}

static void draw_thumbnail(sgl_surf_t *s, sgl_area_t *a, int x, int y, int size,
                           int track, const album_t *album)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    uint16_t side = 0;
    const uint8_t *pixels = local_thumbnail(album ? album->id : track, album != NULL,
                                           app_load_thumbnails(), &side);
    const sgl_pixmap_t art = {.width = side, .height = side,
        .format = SGL_PIXMAP_FMT_RGB565, .bitmap.array = pixels};
    draw_cover(s, a, x, y, size, pixels ? &art : NULL);
#else
    draw_cover(s, a, x, y, size, album ? album_cover(album, false) : track_cover(track));
#endif
}

/* ================================================================== HOME */
enum {
    HOME_TOP = 34,
    HOME_ROW_H = 84,
    HOME_TEXT_X = 26,
    HOME_CHEV_Y1 = 32,
    HOME_CHEV_Y2 = 52,
    HOME_CHEV_X2 = 429,
    HOME_DIV_X2 = 431,
};

static const char *const home_names[] = {
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    "now playing", "music", "playback", "bluetooth", "files", "usb", "settings",
#elif defined(SGL_PLAYER_LIVE_BACKEND)
    "now playing", "music", "playback", "videos", "pictures", "books", "files", "settings",
    "NAS library", "more apps",
#else
    "now playing", "music", "playback", "videos", "pictures", "radio", "files", "settings",
#endif
};

static const int home_acts[] = {
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    A_GO_NP, A_GO_MUSIC, A_GO_PLAYBACK, A_GO_BT, A_GO_FILES, A_GO_USB, A_GO_SETTINGS,
#else
    A_GO_NP, A_GO_MUSIC, A_GO_PLAYBACK, A_TOAST_VIDEOS, A_TOAST_PICTURES, A_TOAST_RADIO,
    A_GO_FILES, A_GO_SETTINGS,
#ifdef SGL_PLAYER_LIVE_BACKEND
    A_NAS_LIBRARY, A_MORE_APPS,
#endif
#endif
};

static struct {
    bool ready;
    int row0_bars_x2;
    sgl_area_t ink[sizeof(home_names) / sizeof(home_names[0])];
} home_metrics;

static void home_metrics_init(void)
{
    if (home_metrics.ready) return;
    const sgl_font_t *font = F(50);
    const int base = ui_baseline(0, HOME_ROW_H, font);
    const int count = (int)(sizeof(home_names) / sizeof(home_names[0]));

    for (int i = 0; i < count; i++) {
        const char *str = home_names[i];
        float pen = (float)HOME_TEXT_X;
        int x1 = SCR_W, y1 = HOME_ROW_H, x2 = -1, y2 = -1;
        while (*str) {
            const uint32_t uni = (unsigned char)*str++;
            const uint32_t idx = sgl_search_unicode_ch_index(font, uni);
            if (!idx) continue;
            const sgl_font_table_t *g = &font->table[idx];
            if (g->box_w && g->box_h) {
                const int gx1 = (int)(pen + 0.5f) + g->ofs_x;
                const int gy1 = base - g->ofs_y - g->box_h;
                const int gx2 = gx1 + g->box_w - 1;
                const int gy2 = base - g->ofs_y - 1;
                if (gx1 < x1) x1 = gx1;
                if (gy1 < y1) y1 = gy1;
                if (gx2 > x2) x2 = gx2;
                if (gy2 > y2) y2 = gy2;
            }
            pen += (float)((g->adv_w + 8) >> 4) - 1.5f;
        }
        if (x2 < x1 || y2 < y1) {
            home_metrics.ink[i] = (sgl_area_t){0, 0, SCR_W - 1, HOME_ROW_H - 1};
        } else {
            home_metrics.ink[i] = (sgl_area_t){
                (int16_t)sgl_max(0, x1 - 1),
                (int16_t)sgl_max(0, y1 - 1),
                (int16_t)sgl_min(SCR_W - 1, x2 + 1),
                (int16_t)sgl_min(HOME_ROW_H - 1, y2 + 1),
            };
        }
    }
    home_metrics.row0_bars_x2 = sgl_min(SCR_W - 1,
                                        HOME_TEXT_X + ui_text_width(font, home_names[0], -1.5f) + 46);
    home_metrics.ready = true;
}

static bool push_home_rect(int x2, int y1, int y2)
{
    if (y1 < HOME_TOP) y1 = HOME_TOP;
    if (y2 >= SCR_H) y2 = SCR_H - 1;
    if (x2 >= SCR_W) x2 = SCR_W - 1;
    if (y1 > y2 || x2 < 0) return false;
    sgl_area_t r = {0, (int16_t)y1, (int16_t)x2, (int16_t)y2};
    sgl_dirty_area_push(&r);
    return true;
}

bool pg_home_damage(int old_scroll, int new_scroll, int old_press, int new_press, bool bars_visible)
{
    const int count = (int)(sizeof(home_names) / sizeof(home_names[0]));
    const int dy = new_scroll >= old_scroll ? (new_scroll - old_scroll) : (old_scroll - new_scroll);
    bool pushed = false;

    if (dy == 0 && old_press == new_press) return false;
    if (dy > 20) return push_home_rect(SCR_W - 1, HOME_TOP, SCR_H - 1);

    home_metrics_init();
    for (int i = 0; i < count; i++) {
        const int old_y = HOME_TOP + i * HOME_ROW_H - old_scroll;
        const int new_y = HOME_TOP + i * HOME_ROW_H - new_scroll;

        if (old_press != new_press) {
            if (old_press != A_NONE && home_acts[i] == old_press) {
                pushed |= push_home_rect(SCR_W - 1, old_y, old_y + HOME_ROW_H - 1);
            }
            if (new_press != A_NONE && home_acts[i] == new_press) {
                pushed |= push_home_rect(SCR_W - 1, new_y, new_y + HOME_ROW_H - 1);
            }
        }
        if (sgl_min(old_y, new_y) >= SCR_H || sgl_max(old_y, new_y) + HOME_ROW_H <= HOME_TOP) continue;

        int y_lo = home_metrics.ink[i].y1;
        int y_hi = home_metrics.ink[i].y2;
        int rx2 = home_metrics.ink[i].x2;
        if (i == 0 && bars_visible) {
            if (36 < y_lo) y_lo = 36;
            if (58 > y_hi) y_hi = 58;
            if (home_metrics.row0_bars_x2 > rx2) rx2 = home_metrics.row0_bars_x2;
        }
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (HOME_CHEV_Y1 < y_lo) y_lo = HOME_CHEV_Y1;
        if (HOME_CHEV_Y2 > y_hi) y_hi = HOME_CHEV_Y2;
        if (HOME_CHEV_X2 > rx2) rx2 = HOME_CHEV_X2;
#endif
        pushed |= push_home_rect(rx2, sgl_min(old_y, new_y) + y_lo, sgl_max(old_y, new_y) + y_hi);

#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (i + 1 < count) {
            const int old_div = old_y + HOME_ROW_H - 1;
            const int new_div = new_y + HOME_ROW_H - 1;
            if (dy <= 10) {
                pushed |= push_home_rect(HOME_DIV_X2, sgl_min(old_div, new_div),
                                         sgl_max(old_div, new_div));
            } else {
                if (old_div >= HOME_TOP && old_div < SCR_H)
                    pushed |= push_home_rect(HOME_DIV_X2, old_div, old_div);
                if (new_div >= HOME_TOP && new_div < SCR_H)
                    pushed |= push_home_rect(HOME_DIV_X2, new_div, new_div);
            }
        }
#endif
    }
    return pushed;
}

void pg_home_sync_hits(int scroll, int *bars_top, int *bars_bot)
{
    const int count = (int)(sizeof(home_names) / sizeof(home_names[0]));
    if (bars_top) *bars_top = 0;
    if (bars_bot) *bars_bot = 0;
    hit_clip_set(HOME_TOP, SCR_H);
    for (int i = 0; i < count; i++) {
        const int y = HOME_TOP + i * HOME_ROW_H - scroll;
        if (y >= SCR_H || y + HOME_ROW_H <= HOME_TOP) continue;
        if (i == 0 && pl_is_playing() && bars_top && bars_bot) {
            const int bt = sgl_max(HOME_TOP, y + 36);
            const int bb = sgl_min(SCR_H, y + 58);
            if (bb > bt) {
                *bars_top = bt;
                *bars_bot = bb;
            }
        }
        hit_add(home_acts[i], 0, 0, 0, y, SCR_W, HOME_ROW_H);
    }
    hit_clip_set(0, SCR_H);
}

void pg_home(sgl_surf_t *s, sgl_area_t *a)
{
    const int count = (int)(sizeof(home_names) / sizeof(home_names[0]));
    const int top = HOME_TOP, row_h = HOME_ROW_H, content = count * row_h;
    int scroll = app_scroll_clamp(top, 460, content);

    ui_home_background(s, a, ASSET_HOME_0 + M.accent);
    if (a->y1 < top || app_collecting_hits()) status_bar(s, a);
    hit_clip_set(top, 460);
    ui_clip(0, top, 460, 460 - top);

    for (int i = 0; i < count; i++) {
        int y = top + i * row_h - scroll;
        bool pr = app_pressed_is(home_acts[i], 0);

        if (y >= 460 || y + row_h <= top) continue;
        if (!app_collecting_hits() && (y > a->y2 || y + row_h <= a->y1)) continue;
        if (pr) {
            ui_fill_rgb(s, a, 0, y, 460, row_h, pl_accent_rgb(M.accent), 46);
            ui_fill(s, a, 0, y, 6, row_h, ui_accent());
        }
        ui_text(s, a, HOME_TEXT_X, y, row_h, F(50), pr ? ui_accent() : C_WHITE, home_names[i], -1.5f);
#ifdef SGL_PLAYER_LOCAL_BACKEND
        ui_icon_chevron_right(s, a, 416, y + (row_h - 18) / 2, 9, 18, C_STATUS);
        if (i + 1 < count) ui_fill_alpha(s, a, HOME_TEXT_X, y + row_h - 1, 405, 1, C_WHITE, 40);
#endif
        if (i == 0 && pl_is_playing()) {
            int tw = ui_text_width(F(50), home_names[i], -1.5f);
            ui_bars(s, a, HOME_TEXT_X + tw + 16, y + 56, app_anim_ms(), true, ui_accent());
            app_note_bars(sgl_max(top, y + 36), sgl_min(460, y + 58));
        }
        hit_add(home_acts[i], 0, 0, 0, y, 460, row_h);
    }
    ui_clip_off();
    hit_clip_set(0, 460);
}

/* ================================================================= MUSIC */
enum { MUSIC_TRACK_THUMB_SIDE = 64, MUSIC_TRACK_ROW_H = 88 };

static void music_song_row(sgl_surf_t *s, sgl_area_t *a, int top, int y, int id, int right)
{
    if (!trk_alive(id)) return;
    const trk_t *t = trk(id);
    const bool current = pl_is_current_track(id);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (right != SCR_W) {
        char duration[TIME_TEXT_SIZE];
        fmt_mmss(duration, t->dur);
        const bool bars = current && pl_is_playing();
        const int tail = bars ? 29 : ui_text_width(&music_font16, duration, 0);
        const int text_w = right - 36 - tail - 100;
        if (current) ui_fill(s, a, 0, y, right, MUSIC_TRACK_ROW_H, C_ROW);
        if (y + 76 > top) draw_thumbnail(s, a, 20, y + 12, MUSIC_TRACK_THUMB_SIDE, id, NULL);
        ui_text_clip(s, a, 100, y + 18, 32, &music_font28, current ? ui_accent() : C_WHITE,
                     t->title, 0, text_w);
        ui_text_clip(s, a, 100, y + 50, 19, &music_font16, C_GRAY, t->artist, 0, text_w);
        if (bars) {
            ui_bars(s, a, right - 49, y + 62, app_anim_ms(), true, ui_accent());
            app_note_bars(sgl_max(top, y + 42), sgl_min(SCR_H, y + 64));
        } else {
            ui_text_right(s, a, right - 20, y + 34, 20, &music_font16, C_GRAY, duration, 0);
        }
        hit_add(A_TRACK, id, PL_TRACKS_ALL, 0, y, right, MUSIC_TRACK_ROW_H);
        return;
    }
#endif
    if (current) ui_fill(s, a, 0, y, right, MUSIC_TRACK_ROW_H, C_ROW);
    if (y + 76 > top) draw_thumbnail(s, a, 20, y + 12, MUSIC_TRACK_THUMB_SIDE, id, NULL);
    ui_text_clip(s, a, 100, y + 18, 32, F(28), current ? ui_accent() : C_WHITE,
                 t->title, 0.0f, right - 160);
    ui_text(s, a, 100, y + 50, 19, F(16), C_GRAY, t->artist, 0.0f);
    if (current && pl_is_playing()) {
        ui_bars(s, a, right - 49, y + 62, app_anim_ms(), true, ui_accent());
        app_note_bars(sgl_max(top, y + 42), sgl_min(SCR_H, y + 64));
    } else {
        char d[TIME_TEXT_SIZE];
        fmt_mmss(d, t->dur);
        ui_text_right(s, a, right - 20, y + 34, 20, F(16), C_GRAY, d, 0.0f);
    }
    hit_add(A_TRACK, id, PL_TRACKS_ALL, 0, y, right, MUSIC_TRACK_ROW_H);
}

static void song_rows(sgl_surf_t *s, sgl_area_t *a, int top, int scroll, int count)
{
    for (int i = scroll / 88; i < count; ++i) {
        const int y = top + i * 88 - scroll;
        if (y >= 460) break;
        if (!app_collecting_hits() && (y > a->y2 || y + 88 <= a->y1)) continue;
#ifdef SGL_PLAYER_LOCAL_BACKEND
        const int id = local_track_at(i);
#else
        const int id = i;
#endif
        music_song_row(s, a, top, y, id, SCR_W);
    }
}

static void music_album_cell(sgl_surf_t *s, sgl_area_t *a, int top, int column, int y, int index)
{
    const int x = 20 + column * 220;
    const album_t *al = album_at(index);
    if (!al) return;
    if (y + ALBUM_GRID_SIDE > top) {
        const uint8_t *detail = NULL;
#if defined(SGL_PLAYER_LOCAL_BACKEND) && defined(ESP_PLATFORM)
        detail = app_album_grid_detail(al->id, x, y, top);
#endif
        if (detail) {
            const sgl_pixmap_t art = {.width = ALBUM_GRID_SIDE, .height = ALBUM_GRID_SIDE,
                .format = SGL_PIXMAP_FMT_RGB565, .bitmap.array = detail};
            draw_cover(s, a, x, y, ALBUM_GRID_SIDE, &art);
        } else {
            draw_thumbnail(s, a, x, y, ALBUM_GRID_SIDE, -1, al);
        }
    }
    ui_text_clip(s, a, x, y + ALBUM_GRID_SIDE + 8, 30, F(22), C_WHITE, al->name, 0.0f, ALBUM_GRID_SIDE);
    ui_text_clip(s, a, x, y + ALBUM_GRID_SIDE + 36, 20, F(14), ui_accent(),
                 al->artist, 0.0f, ALBUM_GRID_SIDE);
    hit_add(A_ALBUM, al->id, 0, x, y, ALBUM_GRID_SIDE, ALBUM_GRID_ROW_H);
}

static void music_artist_row(sgl_surf_t *s, sgl_area_t *a, int y, int index, int right)
{
    char sub[40];
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    if (right != SCR_W) {
        snprintf(sub, sizeof(sub), "%d albums · %d songs", music_index_artist_albums(index), artist_track_count(index));
        ui_text_clip(s, a, 20, y + 18, 40, &music_font32, C_WHITE, artist_at(index), 0, right - 40);
        ui_text(s, a, 20, y + 56, 20, &music_font16, C_GRAY, sub, 0);
        hit_add(A_ARTIST, index, 0, 0, y, right, 88);
        return;
    }
#endif
#ifdef SGL_PLAYER_LIVE_BACKEND
    snprintf(sub, sizeof(sub), "%d songs", artist_track_count(index));
#else
    snprintf(sub, sizeof(sub), "%d albums · %d songs", artist_album_count(index), artist_track_count(index));
#endif
    ui_text_clip(s, a, 20, y + 18, 40, F(32), C_WHITE, artist_at(index), 0.0f, right - 40);
    ui_text(s, a, 20, y + 56, 20, F(16), C_GRAY, sub, 0.0f);
    hit_add(A_ARTIST, index, 0, 0, y, right, 88);
}

static void album_tracks(sgl_surf_t *s, sgl_area_t *a, int album, int start);
static void artist_tracks(sgl_surf_t *s, sgl_area_t *a, int artist, int top);
#ifdef SGL_PLAYER_LOCAL_BACKEND
static void music_folders(sgl_surf_t *s, sgl_area_t *a, int group, int top);

static void music_index_rows(sgl_surf_t *s, sgl_area_t *a, int top, int tab,
                             const music_index_groups_t *groups)
{
    const bool albums = tab == PL_TRACKS_ALBUM;
    const int columns = albums ? 2 : 1;
    const int row_h = albums ? ALBUM_GRID_ROW_H : MUSIC_INDEX_LIST_ROW_H;
    // The last section can also be aligned with the viewport top.
    const int last = 31 - __builtin_clz(groups->mask);
    const int content = sgl_max(groups->y[MUSIC_INDEX_GROUPS], groups->y[last] + SCR_H - top);
    const int scroll = app_music_index_scroll(tab, top, SCR_H, content);
    const int clip_top = app_collecting_hits() ? top : sgl_max(top, a->y1);
    const int clip_bottom = app_collecting_hits() ? SCR_H : sgl_min(SCR_H, a->y2 + 1);
    const int right = albums ? SCR_W : MUSIC_INDEX_CONTENT_W;
    if (clip_top >= clip_bottom || a->x1 >= right) return;
    ui_clip(0, top, right, SCR_H - top);
    for (int group = 0; group < MUSIC_INDEX_GROUPS; ++group) {
        const int section_y = top + groups->y[group] - scroll;
        if (section_y >= clip_bottom) break;
        const uint32_t first = groups->first[group], end = groups->first[group + 1];
        if (first == end || top + groups->y[group + 1] - scroll <= clip_top) continue;
        const int rows_y = section_y + MUSIC_INDEX_HEADER_H;
        if (rows_y > clip_top) {
            const char label[] = {group < 26 ? (char)('A' + group) : '#', '\0'};
            ui_fill(s, a, 0, rows_y - 1, right, 1, sgl_rgb(42, 42, 42));
            ui_text(s, a, 20, section_y, MUSIC_INDEX_HEADER_H, &music_font18, ui_accent(), label, 0);
        }
        const uint32_t skipped = (uint32_t)sgl_max(0, (clip_top - rows_y) / row_h) * columns;
        for (uint32_t i = first + skipped; i < end; ++i) {
            const int y = rows_y + (int)((i - first) / columns) * row_h;
            if (y >= clip_bottom) break;
            const int item = music_index_item(tab, i);
            if (albums) music_album_cell(s, a, top, (i - first) & 1U, y, item);
            else if (tab == PL_TRACKS_ALL) music_song_row(s, a, top, y, local_track_at(item), right);
            else music_artist_row(s, a, y, item, right);
        }
    }
    ui_clip_off();
}
#endif

void pg_music(sgl_surf_t *s, sgl_area_t *a, int tab, int group)
{
#ifdef SGL_PLAYER_LOCAL_BACKEND
    static const char *const tabs[] = { "songs", "albums", "artists", "folders" };
#else
    static const char *const tabs[3] = { "songs", "albums", "artists" };
    (void)group;
#endif
    const int top = 104;
    int x = 64, content, scroll;
    const sgl_font_t *tab_face = F(52);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const bool search = local_letter_index_enabled() && track_count() > 0;
    if (search) tab_face = &music_font52;
#else
    const bool search = false;
#endif

    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    paint_status_bar(s, a, search);

    ui_icon_chevron(s, a, 31, 44, 14, 28, C_WHITE);
    hit_add(A_BACK, 0, 0, 4, 24, 66, 64);

    for (unsigned k = 0; k < SGL_ARRAY_SIZE(tabs) && x - 4 < SCR_W; ++k) {
        const int j = (tab + k) % SGL_ARRAY_SIZE(tabs);
        const int w = ui_text_width(tab_face, tabs[j], search ? -1.5f : 0);
        ui_text(s, a, x, 28, 56, tab_face, k ? sgl_rgb(92, 92, 92) : C_WHITE, tabs[j], -1.5f);
        hit_add(A_TAB, j, 0, x - 4, 22, w + 8, 64);
        x += w + 22;
    }

#ifdef SGL_PLAYER_LOCAL_BACKEND
    if (search) {
        // The icon overlays the end of the heading, with the same black fade
        // and touch target as the prototype. Only header strips need to blend it.
        if (a->y1 < 90 && a->y2 >= 26 && a->x2 >= 368) {
            for (int px = 368; px < 414; ++px)
                ui_fill_alpha(s, a, px, 26, 1, 64, BLACK, (px - 368) * 255 / 46);
            ui_fill(s, a, 414, 26, 46, 64, BLACK);
            /* Antialiased coverage for the SVG in the 30 px box at (410, 43).
             * Trim three empty pixels from its top and left and pack two samples per byte. */
            static const uint8_t icon[24][12] = {
                {0x00, 0x00, 0x00, 0x02, 0x56, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
                {0x00, 0x00, 0x06, 0xdf, 0xff, 0xff, 0xd6, 0x00, 0x00, 0x00, 0x00, 0x00},
                {0x00, 0x02, 0xcf, 0xff, 0xff, 0xff, 0xff, 0xc2, 0x00, 0x00, 0x00, 0x00},
                {0x00, 0x2d, 0xff, 0xfb, 0x76, 0x7b, 0xff, 0xfd, 0x20, 0x00, 0x00, 0x00},
                {0x00, 0xcf, 0xfc, 0x30, 0x00, 0x00, 0x3c, 0xff, 0xc0, 0x00, 0x00, 0x00},
                {0x06, 0xff, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xcf, 0xf6, 0x00, 0x00, 0x00},
                {0x0d, 0xff, 0x30, 0x00, 0x00, 0x00, 0x00, 0x3f, 0xfd, 0x00, 0x00, 0x00},
                {0x2f, 0xfb, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0xff, 0x20, 0x00, 0x00},
                {0x5f, 0xf7, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0xff, 0x50, 0x00, 0x00},
                {0x6f, 0xf6, 0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0xff, 0x60, 0x00, 0x00},
                {0x5f, 0xf7, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0xff, 0x50, 0x00, 0x00},
                {0x2f, 0xfb, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0b, 0xff, 0x20, 0x00, 0x00},
                {0x0d, 0xff, 0x30, 0x00, 0x00, 0x00, 0x00, 0x3f, 0xfd, 0x00, 0x00, 0x00},
                {0x06, 0xff, 0xc1, 0x00, 0x00, 0x00, 0x01, 0xcf, 0xf6, 0x00, 0x00, 0x00},
                {0x00, 0xcf, 0xfc, 0x30, 0x00, 0x00, 0x3c, 0xff, 0xd0, 0x00, 0x00, 0x00},
                {0x00, 0x2d, 0xff, 0xfb, 0x76, 0x7b, 0xff, 0xff, 0xf7, 0x00, 0x00, 0x00},
                {0x00, 0x02, 0xcf, 0xff, 0xff, 0xff, 0xff, 0xdf, 0xff, 0x70, 0x00, 0x00},
                {0x00, 0x00, 0x06, 0xdf, 0xff, 0xff, 0xd6, 0x07, 0xff, 0xf7, 0x00, 0x00},
                {0x00, 0x00, 0x00, 0x02, 0x56, 0x52, 0x00, 0x00, 0x7f, 0xff, 0x70, 0x00},
                {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0xff, 0xf7, 0x00},
                {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7f, 0xff, 0x70},
                {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0xff, 0xf4},
                {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7f, 0xf4},
                {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x40},
            };
            for (int row = 0; row < 24; ++row) {
                int y = 46 + row;
                if (y < a->y1 || y > a->y2) continue;
                for (int col = 0; col < 24; ++col) {
                    uint8_t packed = icon[row][col / 2];
                    uint8_t coverage = col % 2 ? packed & 15 : packed >> 4;
                    if (coverage) ui_fill_alpha(s, a, 413 + col, y, 1, 1, C_WHITE, coverage * 17);
                }
            }
        }
        hit_add(A_GO_MUSIC_SEARCH, 0, 0, 368, 26, 92, 64);
    }
    if (tab == PL_TRACKS_FOLDER) {
        music_folders(s, a, group, top);
        return;
    }
    if (group >= 0 && tab == PL_TRACKS_ALBUM) {
        const album_t *entry = album_by_id(group);
        if (entry) {
            ui_text_clip(s, a, 20, top, 34, F(24), C_WHITE, entry->name, 0, 420);
            album_tracks(s, a, group, top + 34);
            return;
        }
    }
    if (group >= 0 && tab == PL_TRACKS_ARTIST) {
        ui_text_clip(s, a, 20, top, 34, F(24), C_WHITE, artist_at(group), 0, 420);
        artist_tracks(s, a, group, top + 34);
        return;
    }
#endif
    hit_clip_set(top, 460);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const music_index_groups_t *groups = music_index_groups(tab);
    if (group < 0 && groups) {
        music_index_rows(s, a, top, tab, groups);
        return;
    }
#endif
    ui_clip(0, top, 460, 460 - top);
    if (tab == PL_TRACKS_ALL) {
        int n = track_count();
        content = n * 88;
        scroll = app_scroll_rows(top, 460, content, 88, 0);
        if (n == 0) {
#ifdef SGL_PLAYER_LOCAL_BACKEND
            const char *empty = local_library_scanning() ? "Scanning TF card" : "No songs in /MUSIC";
#else
            const char *empty = "No songs found";
#endif
            ui_text_center(s, a, 230, 208, 34, F(22), C_GRAY, empty, 0.0f);
        }
        song_rows(s, a, top, scroll, n);
    } else if (tab == PL_TRACKS_ALBUM) {
        int n = album_count();
        content = ((n + 1) / 2) * ALBUM_GRID_ROW_H;
        scroll = app_scroll_clamp(top, 460, content);
        for (int i = (scroll / ALBUM_GRID_ROW_H) * 2; i < n; i++) {
            int y = top + (i >> 1) * ALBUM_GRID_ROW_H - scroll;
            if (y >= 460) break;
            if (!app_collecting_hits() && (y > a->y2 || y + ALBUM_GRID_ROW_H <= a->y1)) continue;
            music_album_cell(s, a, top, i & 1, y, i);
        }
    } else {
        int n = artist_count();
        content = n * 88;
        scroll = app_scroll_clamp(top, 460, content);
        for (int i = scroll / 88; i < n; i++) {
            int y = top + i * 88 - scroll;
            if (y >= 460) break;
            if (!app_collecting_hits() && (y > a->y2 || y + 88 <= a->y1)) continue;
            music_artist_row(s, a, y, i, SCR_W);
        }
    }
    ui_clip_off();
    scrollbar(s, a, top, 460, content, scroll);
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
static void search_backspace(sgl_surf_t *s, sgl_area_t *a, int cx, int cy)
{
    ui_icon_chevron(s, a, cx - 10, cy - 6, 7, 12, C_WHITE);
    ui_fill(s, a, cx - 3, cy - 6, 14, 1, C_WHITE);
    ui_fill(s, a, cx - 3, cy + 6, 14, 1, C_WHITE);
    ui_fill(s, a, cx + 10, cy - 6, 1, 13, C_WHITE);
    for (int i = 0; i <= 10; ++i) {
        ui_fill(s, a, cx - 2 + i, cy - 5 + i, 1, 2, C_WHITE);
        ui_fill(s, a, cx - 2 + i, cy + 5 - i, 1, 2, C_WHITE);
    }
}

void pg_music_search(sgl_surf_t *s, sgl_area_t *a, bool keypad)
{
    static const char *const letters[] = {"#", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"};
    enum { TOP = 146, KEYPAD_TOP = 244, KEYPAD_H = 216, GAP = 2, KEY_W = 152 };
    const int bottom = keypad ? KEYPAD_TOP : SCR_H;
    const char *query = music_search_query();
    const int count = music_search_count();
    const int content = count * MUSIC_TRACK_ROW_H;
    const int scroll = app_scroll_clamp(TOP, bottom, content);
    ui_fill(s, a, 0, 0, SCR_W, SCR_H, BLACK);
    paint_status_bar(s, a, true);
    ui_icon_chevron(s, a, 22, 40, 14, 28, C_WHITE);
    ui_text(s, a, 56, 26, 56, &music_font46, C_WHITE, "search", -1.5f);
    hit_add(A_BACK, 0, 0, 14, 26, 172, 56);
    ui_fill(s, a, 20, 136, 420, 2, ui_accent());
    if (*query) {
        char found[24];
        snprintf(found, sizeof(found), "%d found", count);
        ui_text_clip(s, a, 20, 90, 46, &music_font32, C_WHITE, query, 6, 326);
        if (!music_search_pending())
            ui_text_right(s, a, 440, 90, 46, &music_font16, C_GRAY, found, 0);
    } else {
        ui_text(s, a, 20, 90, 46, &music_font17, C_GRAY, "initials · pinyin works too", 0);
    }
    hit_clip_set(TOP, bottom);
    ui_clip(0, TOP, SCR_W, bottom - TOP);
    if (music_search_pending()) ui_text(s, a, 20, TOP + 30, 24, F(18), C_GRAY, "searching...", 0);
    else if (*query && count == 0) ui_text(s, a, 20, TOP + 30, 24, &music_font18, C_GRAY, "no match", 0);
    for (int i = scroll / MUSIC_TRACK_ROW_H; i < count; ++i) {
        const int y = TOP + i * MUSIC_TRACK_ROW_H - scroll;
        if (y >= bottom) break;
        if (!app_collecting_hits() && (y > a->y2 || y + MUSIC_TRACK_ROW_H <= a->y1)) continue;
        const int id = music_search_track(i);
        if (!trk_alive(id)) continue;
        const trk_t *track = trk(id);
        if (y + 76 > TOP && y + 12 < bottom) draw_thumbnail(s, a, 20, y + 12, MUSIC_TRACK_THUMB_SIDE, id, NULL);
        ui_text_clip(s, a, 100, y + 22, 26, &music_font22, C_WHITE, track->title, 0, 340);
        ui_text_clip(s, a, 100, y + 48, 19, &music_font14, C_GRAY, track->artist, 0, 340);
        hit_add(A_TRACK, id, PL_TRACKS_ALL, 0, y, SCR_W, MUSIC_TRACK_ROW_H);
    }
    ui_clip_off();
    hit_clip_set(0, SCR_H);
    scrollbar(s, a, TOP, bottom, content, scroll);
    if (!keypad) {
        hit_add(A_SEARCH_KEYPAD, 0, 0, MUSIC_SEARCH_BUTTON_X, MUSIC_SEARCH_BUTTON_Y,
                MUSIC_SEARCH_BUTTON_W, MUSIC_SEARCH_BUTTON_H);
        return;
    }

    ui_fill(s, a, 0, KEYPAD_TOP, SCR_W, KEYPAD_H, sgl_rgb(20, 20, 22));
    for (int i = 0; i < 12; ++i) {
        const int x = i % 3 * (KEY_W + GAP);
        const int row = i / 3;
        const int y = KEYPAD_TOP + (row * (KEYPAD_H + GAP) + 2) / 4;
        const int h = KEYPAD_TOP + ((row + 1) * (KEYPAD_H + GAP) + 2) / 4 - GAP - y;
        const int cx = x + KEY_W / 2;
        ui_fill(s, a, x, y, KEY_W, h, sgl_rgb(29, 29, 33));
        if (i < 9) {
            const char digit[] = {(char)('1' + i), '\0'};
            const int label_y = y + (h - 41) / 2;
            ui_text_center(s, a, cx, label_y, 26, &music_font26, C_WHITE, digit, 0);
            ui_text_center(s, a, cx, label_y + 26, 15, &music_font11, C_WHITE, letters[i], 2);
        } else if (i == 9) {
            search_backspace(s, a, cx, y + h / 2);
        } else {
            ui_text_center(s, a, cx, y, h, &music_font20, C_WHITE, i == 10 ? "clear" : "hide", 0);
        }
        const int key = i < 9 ? i + 1 : i == 9 ? MUSIC_SEARCH_BACKSPACE : MUSIC_SEARCH_CLEAR;
        hit_add(i == 11 ? A_SEARCH_KEYPAD : A_SEARCH_KEY, key, 0, x, y, KEY_W, h);
    }
}
#endif

/* ================================================================= ALBUM */
void pg_album(sgl_surf_t *s, sgl_area_t *a, int album)
{
    const album_t *entry = album_by_id(album);
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    if (a->y1 < 32 || app_collecting_hits()) status_bar(s, a);
    if (a->y1 < 92 || app_collecting_hits()) header(s, a, entry ? entry->name : "album");
    if (entry) album_tracks(s, a, album, 92);
}

static void album_tracks(sgl_surf_t *s, sgl_area_t *a, int album, int start)
{
    const int prefix = ALBUM_THUMB_SIDE + 24;
    const album_t *entry = album_by_id(album);
    const int n = album_track_count(album);
    const int content = prefix + n * 72;
    const int scroll = app_scroll_rows(start, SCR_H, content, 72, prefix);
    const int head_y = start - scroll;
    const int info_x = 40 + ALBUM_THUMB_SIDE;
    hit_clip_set(start, SCR_H);
    ui_clip(0, start, SCR_W, SCR_H - start);
    if (head_y + prefix > start &&
        (app_collecting_hits() || (head_y <= a->y2 && head_y + prefix > a->y1))) {
        if (head_y + 8 + ALBUM_THUMB_SIDE > start)
            draw_thumbnail(s, a, 20, head_y + 8, ALBUM_THUMB_SIDE, -1, entry);
        ui_text_clip(s, a, info_x, head_y + 6, 30, F(24), ui_accent(), entry->artist,
                     0.0f, SCR_W - info_x - 20);
        char sub[24];
        snprintf(sub, sizeof(sub), "%d songs", n);
        ui_text(s, a, info_x, head_y + 42, 20, F(16), C_GRAY, sub, 0.0f);
        const char *label = "play all";
        const int bw = ui_text_width(F(20), label, 0.0f) + 62;
        ui_frame(s, a, info_x, head_y + 62, bw, 44, 2, C_WHITE);
        ui_icon_play(s, a, info_x + 16, head_y + 72, 24, C_WHITE);
        ui_text(s, a, info_x + 40, head_y + 62, 41, F(20), C_WHITE, label, 0.0f);
        hit_add(A_PLAY_ALL, album, 0, info_x, head_y + 62, bw, 44);
    }

    for (int i = sgl_max(0, (scroll - prefix) / 72); i < n; i++) {
        int y = head_y + prefix + i * 72;
        if (y >= 460) break;
        if (!app_collecting_hits() && (y > a->y2 || y + 72 <= a->y1)) continue;
        int id = album_track_at(album, i);
        if (id < 0) continue;
        const trk_t *t = trk(id);
        bool cur = pl_is_current_track(t->id);
        char num[12], d[TIME_TEXT_SIZE];

        if (cur) ui_fill(s, a, 0, y, 460, 72, C_ROW);
        snprintf(num, sizeof(num), "%d", i + 1);
        ui_text(s, a, 20, y + 26, 20, F(16), C_GRAY, num, 0.0f);
        ui_text_clip(s, a, 60, y + 20, 32, F(28), cur ? ui_accent() : C_WHITE,
                     t->title, 0.0f, 330);
        if (cur && pl_is_playing()) {
            ui_bars(s, a, 411, y + 54, app_anim_ms(), true, ui_accent());
            app_note_bars(sgl_max(start, y + 34), sgl_min(460, y + 56));
        } else {
            fmt_mmss(d, t->dur);
            ui_text_right(s, a, 440, y + 20, 20, F(16), C_GRAY, d, 0.0f);
        }
        hit_add(A_TRACK, t->id, PL_TRACKS_ALBUM, 0, y, 460, 72);
    }
    ui_clip_off();
    scrollbar(s, a, start, SCR_H, content, scroll);
}

/* ================================================================ ARTIST */
void pg_artist(sgl_surf_t *s, sgl_area_t *a, int artist)
{
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    if (a->y1 < 32 || app_collecting_hits()) status_bar(s, a);
    if (a->y1 < 92 || app_collecting_hits()) header(s, a, artist_at(artist));
    artist_tracks(s, a, artist, 92);
}

static void artist_tracks(sgl_surf_t *s, sgl_area_t *a, int artist, int top)
{
    const int nalb = artist_album_count(artist), nsong = artist_track_count(artist);
    const int prefix = 257;
    const int content = prefix + nsong * 88;
    const int scroll = app_scroll_rows(top, 460, content, 88, prefix);

    hit_clip_set(top, 460);
    ui_clip(0, top, 460, 460 - top);

    int y = top;
    if (app_collecting_hits() || (y + 41 - scroll > a->y1 && y + 14 - scroll <= a->y2)) {
        ui_text(s, a, 20, y + 14 - scroll, 27, F(20), ui_accent(), "albums", 0.0f);
    }
    y += 49;

    {
        const int hcontent = nalb > 0 ? 20 + nalb * 144 - 16 + 20 : 0;
        const int yy = y - scroll;
        const int hscroll = app_hscroll_clamp(sgl_max(top, yy), sgl_min(460, yy + 159), hcontent);

        if (yy < 460 && yy + 159 > top &&
            (app_collecting_hits() || (yy <= a->y2 && yy + 159 > a->y1))) {
            const bool draw_art = app_collecting_hits() || (yy <= a->y2 && yy + 128 > a->y1);
            const bool draw_lbl = app_collecting_hits() || (yy + 134 <= a->y2 && yy + 157 > a->y1);
            for (int i = 0; i < nalb; i++) {
                const int ax = 20 + i * 144 - hscroll;
                if (ax + 128 <= 0 || ax >= SCR_W) continue;
                const album_t *entry = album_by_id(artist_album_at(artist, i));
                if (entry == NULL) continue;
                if (draw_art && yy + 128 > top) draw_thumbnail(s, a, ax, yy, 128, -1, entry);
                if (draw_lbl) ui_text_clip(s, a, ax, yy + 134, 23, F(17), C_WHITE, entry->name, 0.0f, 128);
                const int hx0 = sgl_max(0, ax);
                const int hx1 = sgl_min(SCR_W, ax + 128);
                if (hx1 > hx0) hit_add(A_ALBUM, entry->id, 0, hx0, yy, hx1 - hx0, 159);
            }
        }
    }
    y += 159;

    if (app_collecting_hits() || (y + 41 - scroll > a->y1 && y + 14 - scroll <= a->y2)) {
        ui_text(s, a, 20, y + 14 - scroll, 27, F(20), ui_accent(), "songs", 0.0f);
    }
    y += 49;

    for (int i = sgl_max(0, (scroll + top - y) / 88); i < nsong; i++) {
        int ry = y + i * 88 - scroll;
        if (ry >= 460) break;
        if (!app_collecting_hits() && (ry > a->y2 || ry + 88 <= a->y1)) continue;
        int id = artist_track_at(artist, i);
        if (id < 0) continue;
        const trk_t *t = trk(id);
        bool cur = pl_is_current_track(t->id);
        if (cur) ui_fill(s, a, 0, ry, 460, 88, C_ROW);
        if (ry + 76 > top) draw_thumbnail(s, a, 20, ry + 12, 64, t->id, NULL);
        ui_text_clip(s, a, 100, ry + 18, 32, F(28), cur ? ui_accent() : C_WHITE,
                     t->title, 0.0f, 300);
        ui_text(s, a, 100, ry + 50, 19, F(16), C_GRAY, t->artist, 0.0f);
        if (cur && pl_is_playing()) {
            ui_bars(s, a, 411, ry + 62, app_anim_ms(), true, ui_accent());
            app_note_bars(sgl_max(top, ry + 42), sgl_min(460, ry + 64));
        } else {
            char d[TIME_TEXT_SIZE];
            fmt_mmss(d, t->dur);
            ui_text_right(s, a, 440, ry + 34, 20, F(16), C_GRAY, d, 0.0f);
        }
        hit_add(A_TRACK, t->id, PL_TRACKS_ARTIST, 0, ry, 460, 88);
    }
    ui_clip_off();
    scrollbar(s, a, top, 460, content, scroll);
}

/* ============================================================ NOW PLAYING */
enum { LYRIC_X = 28, LYRIC_SCROLL_W = 404, LYRIC_MAX_RUNS = 8 };

typedef struct {
    const char *text;
    const sgl_font_t *font;
    int id, x, y, height, scroll_x;
    sgl_color_t color;
} lyric_run_t;

static const sgl_area_t lyric_viewport = {0, LYRIC_VIEW_TOP, SCR_W - 1, LYRIC_VIEW_BOTTOM - 1};

static void lyric_slot_box(int k, int *y_out, int *h_out)
{
    int y, h = 56;

    if (k <= -3)      y = 96 + (k + 2) * 56;
    else if (k == -2) y = 96;
    else if (k == -1) y = 152;
    else if (k == 0)  { y = 208; h = 100; }
    else if (k == 1)  y = 308;
    else if (k == 2)  y = 364;
    else              y = 364 + (k - 2) * 56;
    *y_out = y;
    *h_out = h;
}

static int lyric_layout(lyric_run_t runs[LYRIC_MAX_RUNS])
{
    int from_idx = 0, to_idx = 0, ease = 1024;
    const bool anim = app_lyric_anim(&from_idx, &to_idx, &ease);
    const int center = anim ? to_idx : pl_lyric_index();
    const int count = pl_lyric_count();
    const int k_min = anim ? -3 : -2;
    const int k_max = anim ? 3 : 2;

    int sx_pri = 0, sx_tr = 0;
    if (!anim) app_lyric_scroll_cached(&sx_pri, &sx_tr);

    int used = 0;
    for (int k = k_min; k <= k_max; k++) {
        const int li = center + k;
        if (li < 0 || li >= count) continue;

        int y0, h0, y1, h1;
        lyric_slot_box(k, &y1, &h1);
        int y = y1;
        if (anim) {
            lyric_slot_box(li - from_idx, &y0, &h0);
            const int cy0 = y0 + h0 / 2;
            const int cy1 = y1 + h1 / 2;
            const int cy = cy0 + (((cy1 - cy0) * ease + 512) >> 10);
            y = cy - h1 / 2;
        }
        const char *line = pl_lyric_line(li);
        if (line == NULL || line[0] == '\0') continue;

        const int ak = k < 0 ? -k : k;
        const sgl_color_t c = (k == 0) ? ui_accent() : (ak == 1 ? C_LYRIC2 : C_LYRIC1);
        if (k == 0) {
            const char *trans = pl_lyric_trans(li);
            const bool bilingual = (trans != NULL && trans[0] != '\0');
            if (bilingual) {
                runs[used++] = (lyric_run_t){line, F(36), li * 2, LYRIC_X, y + 6, 46, sx_pri, c};
                runs[used++] = (lyric_run_t){trans, F(24), li * 2 + 1, LYRIC_X, y + 54, 34, sx_tr, c};
            } else {
                runs[used++] = (lyric_run_t){line, F(48), li * 2, LYRIC_X, y, h1, sx_pri, c};
            }
        } else {
            const int fsz = (ak == 1) ? 32 : 24;
            runs[used++] = (lyric_run_t){line, F(fsz), li * 2, LYRIC_X, y, h1, -1, c};
        }
    }

#ifdef SGL_PLAYER_LIVE_BACKEND
    if (count <= 0) {
        const char *message = "no synced lyrics";
        const int x = SCR_W / 2 - ui_text_width(F(24), message, 0.0f) / 2;
        runs[used++] = (lyric_run_t){message, F(24), -1, x, 202, 52, -1, C_GRAY};
    }
#endif
    return used;
}

static sgl_area_t lyric_run_clip(const lyric_run_t *run)
{
    /* Use the same font-height guard as draw_text for every strip width and height. */
    const int baseline = ui_baseline(run->y, run->height, run->font);
    const int bottom = baseline + run->font->base_line + 4;
    return (sgl_area_t){
        0, sgl_max(lyric_viewport.y1, sgl_max(run->y, bottom - run->font->font_height - 8)),
        SCR_W - 1, sgl_min(lyric_viewport.y2, sgl_min(run->y + run->height - 1, bottom)),
    };
}

typedef struct {
    lyric_run_t run;
    sgl_area_t ink, bounds;
    bool exact;
} lyric_damage_t;

static lyric_damage_t shown_lyrics[LYRIC_MAX_RUNS];
static int shown_lyric_count;

static sgl_area_t lyric_run_bounds(const lyric_damage_t *damage)
{
    const lyric_run_t *run = &damage->run;
    sgl_area_t clip = lyric_run_clip(run);
    if (run->scroll_x >= 0) {
        clip.x1 = run->x;
        clip.x2 = run->x + LYRIC_SCROLL_W - 1;
    }
    if (!damage->exact) return clip;

    sgl_area_t ink = damage->ink;
    if (ink.x1 > ink.x2 || ink.y1 > ink.y2 || clip.y1 > clip.y2) return (sgl_area_t){0, 0, -1, -1};
    const int x = run->x - sgl_max(0, run->scroll_x);
    const int baseline = ui_baseline(run->y, run->height, run->font);
    ink.x1 += x;
    ink.x2 += x;
    ink.y1 += baseline;
    ink.y2 += baseline;
    if (!sgl_area_selfclip(&clip, &ink)) return (sgl_area_t){0, 0, -1, -1};
    return clip;
}

static bool push_lyric_bounds(sgl_area_t bounds)
{
    if (bounds.x1 > bounds.x2 || bounds.y1 > bounds.y2) return false;
#if defined(SGL_PLAYER_DIAG_LYRIC_LEFT_EDGE)
    bounds.x1 = 0;
#elif defined(SGL_PLAYER_DIAG_LYRIC_PAD_LEFT)
    bounds.x1 = sgl_max(0, bounds.x1 - 4);
#endif
    sgl_dirty_area_push(&bounds);
    return true;
}

bool pg_lyric_damage(bool full)
{
    lyric_run_t runs[LYRIC_MAX_RUNS];
    lyric_damage_t next[LYRIC_MAX_RUNS];
    const int count = lyric_layout(runs);
    unsigned matched = 0;
    bool pushed = false;

    for (int i = 0; i < count; i++) {
        const lyric_run_t *run = &runs[i];
        const lyric_damage_t *old = NULL;
        if (!full) {
            for (int j = 0; j < shown_lyric_count; j++) {
                if (shown_lyrics[j].run.id == run->id) {
                    old = &shown_lyrics[j];
                    matched |= 1U << j;
                    break;
                }
            }
        }
        const bool same_text = old && old->run.text == run->text && old->run.font == run->font &&
                               (old->run.scroll_x < 0) == (run->scroll_x < 0);
        if (same_text && old->run.x == run->x && old->run.y == run->y &&
            old->run.height == run->height && old->run.scroll_x == run->scroll_x &&
            old->run.color.full == run->color.full) {
            next[i] = *old;
            continue;
        }

        next[i].run = *run;
        if (same_text) {
            next[i].ink = old->ink;
            next[i].exact = old->exact;
        } else {
            const bool ellipsis = run->scroll_x < 0;
            next[i].exact = ui_text_ink(run->font, run->text, ellipsis ? 412 : LYRIC_SCROLL_W,
                                        ellipsis, &next[i].ink);
        }
        next[i].bounds = lyric_run_bounds(&next[i]);
        if (!full) {
            if (old) pushed |= push_lyric_bounds(old->bounds);
            pushed |= push_lyric_bounds(next[i].bounds);
        }
    }
    if (!full) {
        for (int j = 0; j < shown_lyric_count; j++) {
            if (!(matched & (1U << j))) pushed |= push_lyric_bounds(shown_lyrics[j].bounds);
        }
    }

    memcpy(shown_lyrics, next, (size_t)count * sizeof(*next));
    shown_lyric_count = count;
    return pushed;
}

static void np_lyrics_layer(sgl_surf_t *s, sgl_area_t *a)
{
    if (a->y1 < 88 || app_collecting_hits()) {
        ui_icon_chevron(s, a, 22, 38, 14, 28, C_WHITE);
        ui_text(s, a, 56, 32, 40, F(24), C_WHITE, "lyrics", 0.0f);
        hit_add(A_LYR_CLOSE, 0, 0, 0, 22, 140, 66);
    }

    if (a->y2 < lyric_viewport.y1 || a->y1 > lyric_viewport.y2) return;
    lyric_run_t runs[LYRIC_MAX_RUNS];
    const int count = lyric_layout(runs);
    for (int i = 0; i < count; i++) {
        const lyric_run_t *run = &runs[i];
        sgl_area_t clip = lyric_run_clip(run);
        if (clip.y1 > clip.y2 || !sgl_area_selfclip(&clip, a)) continue;
        ui_clip(clip.x1, clip.y1, clip.x2 - clip.x1 + 1, clip.y2 - clip.y1 + 1);
        const bool ppa = ui_rgb888_text_begin(s, clip);
        if (run->scroll_x >= 0) {
            ui_text_scroll(s, a, run->x, run->y, run->height, run->font,
                           run->color, run->text, 0.0f, LYRIC_SCROLL_W, run->scroll_x);
        } else {
            ui_text_clip(s, a, run->x, run->y, run->height, run->font,
                         run->color, run->text, 0.0f, 412);
        }
        if (ppa) ui_rgb888_text_end(s, ui_rgb888_color(run->color));
        ui_clip_off();
    }
}

typedef struct {
    int position, duration;
    bool playing, remote, controls;
    const char *title, *artist, *album, *device;
    char details[96];
} playback_view_t;

#ifdef SGL_PLAYER_LOCAL_BACKEND
static const char *bt_codec_label(uint8_t codec)
{
    static const char *const names[] = {NULL, "SBC", "LDAC", "aptX", "aptX HD", "aptX LL", "AAC"};
    const char *name = codec < SGL_ARRAY_SIZE(names) ? names[codec] : NULL;
    return name ? name : "A2DP";
}

static void bluetooth_format(char *text, size_t capacity, const bt_audio_info_t *bt)
{
    const char *codec = bt_codec_label(bt->codec);
    const unsigned rate = bt->sample_rate;
    if (!rate || bt->codec == BT_CODEC_UNKNOWN) snprintf(text, capacity, "A2DP");
    else if (rate % 1000) snprintf(text, capacity, "%s · %u.%u kHz · A2DP", codec, rate / 1000, rate % 1000 / 100);
    else snprintf(text, capacity, "%s · %u kHz · A2DP", codec, rate / 1000);
}
#endif

static void np_gradient(sgl_surf_t *s, sgl_area_t *a, int start, int end, int from, int to)
{
    if (ui_rgb888_gradient(s, a, ui_offset(), start, end, from, to)) return;
    const int first = sgl_max(start, a->y1);
    const int last = sgl_min(end, a->y2 + 1);
    const int span = end - start;
    for (int y = first; y < last; ++y) {
        const int step = y - start;
        const int opacity = (from * (span - step) + to * step + span / 2) / span;
        ui_fill_alpha_dither(s, a, 0, y, 460, 1, BLACK, (uint8_t)opacity);
    }
}

static void np_progress(sgl_surf_t *s, sgl_area_t *a, const playback_view_t *v, bool compact)
{
    const int position = sgl_clamp(v->position, 0, v->duration);
    const int width = compact ? 310 : 404;
    const int filled = v->duration > 0 ? (int)((int64_t)width * position / v->duration) : 0;
    char time[TIME_TEXT_SIZE];
    if (compact) {
        if (v->playing) ui_icon_pause(s, a, 28, 428, 22, ui_accent());
        else ui_icon_play(s, a, 28, 428, 22, ui_accent());
        if (v->controls) hit_add(A_PP, 0, 0, 20, 420, 36, 40);
        ui_fill(s, a, 64, 437, width, 3, TRACKLINE);
        ui_fill(s, a, 64, 437, filled, 3, ui_accent());
        fmt_mmss(time, (v->duration - position) / 1000);
        ui_text_right(s, a, 432, 428, 20, F(14), C_SUB, v->duration ? time : "--:--", 0.0f);
        return;
    }

    ui_fill(s, a, 28, 417, width, 4, TRACKLINE);
    ui_fill(s, a, 28, 417, filled, 4, ui_accent());
    if (!v->remote && v->duration) {
        ui_fill(s, a, 28 + filled - 5, 403, 10, 30, C_WHITE);
        slider_add(SL_PG, 28, 396, 404, 44, 0);
    }
    fmt_mmss(time, position / 1000);
    ui_text(s, a, 28, 438, 20, F(14), C_SUB, v->duration ? time : "--:--", 0.0f);
    ui_text_center(s, a, 230, 438, 20, F(14), C_SUB, v->details, 0.0f);
    fmt_mmss(time, v->duration / 1000);
    ui_text_right(s, a, 432, 438, 20, F(14), C_SUB, v->duration ? time : "--:--", 0.0f);
}

static void np_identity(sgl_surf_t *s, sgl_area_t *a, const playback_view_t *v, bool compact)
{
    ui_text_clip(s, a, 28, compact ? 304 : 308, compact ? 50 : 42, F(compact ? 44 : 36),
                 C_WHITE, v->title, -1.2f, 404);
    const sgl_font_t *font = F(compact ? 20 : 18);
    const int y = compact ? 360 : 350;
    const int artist_limit = *v->album ? 200 : 404;
    ui_text_clip(s, a, 28, y, 24, font, ui_accent(), v->artist, 0.0f, artist_limit);
    if (*v->album) {
        int x = 28 + sgl_min(artist_limit, ui_text_width(font, v->artist, 0.0f));
        if (*v->artist) {
            ui_text(s, a, x + 6, y, 24, font, C_SUB, "·", 0.0f);
            x += 20;
        }
        ui_text_clip(s, a, x, y, 24, font, C_SUB, v->album, 0.0f, 432 - x);
    }
    if (compact) ui_text_clip(s, a, 28, 389, 20, F(14), C_SUB, v->details, 0.0f, 404);
}

static void np_toolbar(sgl_surf_t *s, sgl_area_t *a, const playback_view_t *v)
{
    const int center_y = 52;
    ui_icon_chevron(s, a, 22, center_y - 14, 14, 28, C_WHITE);
    hit_add(A_CTL_BACK, 0, 0, 0, 26, v->remote ? 316 : 238, 56);
    if (v->remote) {
        ui_icon_bluetooth(s, a, 56, center_y - 11, 22, false, C_WHITE);
        ui_text_clip(s, a, 88, center_y - 20, 40, F(24), C_WHITE, v->device, 0.0f, 225);
        ui_icon_bluetooth(s, a, 398, center_y - 16, 32, true, C_WHITE);
        hit_add(A_BT_STOP, 0, 0, 380, 26, 66, 56);
        return;
    }
    ui_text(s, a, 56, center_y - 20, 40, F(24), C_WHITE, "now playing", 0.0f);
    ui_icon_shuffle(s, a, 266, center_y - 16, 32, M.shuffle ? ui_accent() : C_WHITE);
    ui_icon_repeat(s, a, 332, center_y - 16, 32, M.repeat == 2, M.repeat ? ui_accent() : C_WHITE);
    ui_icon_list_play(s, a, 398, center_y - 16, 32, C_WHITE);
    hit_add(A_SHUF, 0, 0, 250, 26, 64, 56);
    hit_add(A_REPEAT, 0, 0, 316, 26, 64, 56);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    hit_add(A_GO_CURRENT_MUSIC, 0, 0, 382, 26, 64, 56);
#else
    hit_add(A_GO_MUSIC, 0, 0, 382, 26, 64, 56);
#endif
}

static void np_transport(sgl_surf_t *s, sgl_area_t *a, const playback_view_t *v)
{
    const sgl_color_t icon = v->controls ? C_WHITE : C_GRAY;
    ui_ring(s, a, 76, 232, 42, 3, icon);
    ui_icon_skip(s, a, 76, 232, 32, true, icon);
    ui_circle(s, a, 230, 230, 64, v->controls ? ui_accent() : C_GRAY);
    if (v->playing) ui_icon_pause(s, a, 202, 202, 56, BLACK);
    else ui_icon_play(s, a, 202, 202, 56, BLACK);
    ui_ring(s, a, 384, 232, 42, 3, icon);
    ui_icon_skip(s, a, 384, 232, 32, false, icon);
    if (!v->controls) return;
    hit_add(A_PREV, 0, 0, 34, 190, 84, 84);
    hit_add(A_PP, 0, 0, 166, 166, 128, 128);
    hit_add(A_NEXT, 0, 0, 342, 190, 84, 84);
}

static void np_dimmed_cover(sgl_surf_t *s, sgl_area_t *a, const sgl_pixmap_t *cover)
{
    if (cover) {
        ui_blit_dim(s, a, 0, 0, SCR_W, SCR_H, cover);
    } else {
        draw_cover(s, a, 0, 0, SCR_W, NULL);
        ui_fill_alpha(s, a, 0, 0, SCR_W, SCR_H, BLACK, 187);
    }
}

void pg_np(sgl_surf_t *s, sgl_area_t *a)
{
    const trk_t *t = cur_trk();
    playback_view_t v = {
        .position = app_playhead_position_ms(), .duration = pl_duration_ms(),
        .playing = pl_is_playing(), .controls = true, .title = t->title,
        .artist = t->artist, .album = t->album,
    };
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    bt_audio_info_t bt;
    bt_audio_info(&bt);
    v.remote = bt.mode == BT_AUDIO_RECEIVE &&
        (bt.state == BT_AUDIO_CONNECTED || bt.state == BT_AUDIO_STREAMING);
    uint16_t width = 0, height = 0;
    cover_pixel_format_t format = COVER_RGB565;
    const uint8_t *pixels = v.remote ? bt_audio_cover(&width, &height, &format)
                                     : local_cover_pixels(&width, &height, &format);
    const sgl_pixmap_t artwork = {.width = width, .height = height,
        .format = format == COVER_RGB888 ? SGL_PIXMAP_FMT_RGB888 : SGL_PIXMAP_FMT_RGB565,
        .bitmap.array = pixels};
    const sgl_pixmap_t *cover = pixels ? &artwork : NULL;
    if (v.remote) {
        v.title = bt.title[0] ? bt.title : "bluetooth audio";
        v.artist = bt.artist;
        v.album = "";
        v.device = bt.device[0] ? bt.device : "bluetooth";
        v.position = (int)sgl_min(bt.position_ms, INT32_MAX);
        v.duration = (int)sgl_min(bt.duration_ms, INT32_MAX);
        v.playing = bt.remote_controls ? bt.remote_playing : bt.state == BT_AUDIO_STREAMING;
        v.controls = bt.remote_controls;
        bluetooth_format(v.details, sizeof(v.details), &bt);
    } else if (!M.ly) {
        local_playback_details(v.details, sizeof(v.details));
        if (bt.mode == BT_AUDIO_SEND && (bt.state == BT_AUDIO_CONNECTED || bt.state == BT_AUDIO_STREAMING)) {
            size_t used = strlen(v.details);
            snprintf(v.details + used, sizeof(v.details) - used, "%s%s", used ? " → " : "",
                     bt_codec_label(bt.codec));
        }
    }
#elif defined(SGL_PLAYER_LIVE_BACKEND)
    const sgl_pixmap_t *cover = sgl_current_cover();
#else
    const sgl_pixmap_t *cover = album_cover(album_by_id(track_album_index(t->id)), true);
#endif
    const bool lyrics = M.ly && !v.remote;
#if defined(ESP_PLATFORM)
    if (M.ly && v.remote) panel_lyric_backdrop_invalidate();
#endif
    if (lyrics) {
#if defined(ESP_PLATFORM)
        panel_lyric_backdrop(s, a, cover, t->id, M.accent, np_dimmed_cover);
#else
        np_dimmed_cover(s, a, cover);
#endif
        np_lyrics_layer(s, a);
    } else if (M.c) {
        np_dimmed_cover(s, a, cover);
    } else {
        draw_cover(s, a, 0, 0, 460, cover);
        np_gradient(s, a, 0, 90, 153, 0);
        np_gradient(s, a, 278, 326, 0, 187);
        ui_fill_alpha(s, a, 0, 326, 460, 134, BLACK, 187);
    }
    if (a->y1 < 32) status_bar(s, a);
    if (!lyrics) {
        if (M.c) {
            np_toolbar(s, a, &v);
            np_transport(s, a, &v);
        }
        np_identity(s, a, &v, !M.c);
    }
    if (a->y2 >= 396 || app_collecting_hits()) np_progress(s, a, &v, lyrics || !M.c);
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const char *notice = v.remote ? NULL : local_playback_notice();
    if (notice) {
        ui_fill_alpha(s, a, 0, 278, 460, 26, BLACK, 180);
        ui_text_center(s, a, 230, 278, 26, F(17), C_WHITE, notice, 0.0f);
    }
#endif
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
void pg_bluetooth(sgl_surf_t *s, sgl_area_t *a)
{
    bt_audio_info_t bt;
    bt_audio_info(&bt);
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "bluetooth");
    ui_ring(s, a, 230, 197, 110, 2, sgl_rgb(47, 39, 36));
    ui_ring(s, a, 230, 197, 75, 2, sgl_rgb(86, 66, 54));
    ui_circle(s, a, 230, 197, 48, ui_accent());
    ui_icon_bluetooth(s, a, 204, 171, 52, false, BLACK);
    const bool error = bt.mode == BT_AUDIO_RECEIVE && bt.state == BT_AUDIO_ERROR;
    const bool waiting = bt.mode == BT_AUDIO_RECEIVE && bt.state == BT_AUDIO_WAITING;
    ui_text_center(s, a, 230, 296, 36, F(30), C_WHITE,
                   error ? "bluetooth unavailable" : waiting ? "waiting for a device" : "connecting...", 0);
    if (waiting) ui_text_center(s, a, 230, 337, 24, F(17), C_SUB, "pair with SGL Player on your phone", 0);
    ui_text_center(s, a, 230, 372, 23, F(14), C_GRAY, "A2DP sink · AVRCP (title, artist, cover)", 0);
    ui_frame(s, a, 133, 404, 194, 44, 2, C_WHITE);
    ui_text_center(s, a, 230, 404, 44, F(20), C_WHITE, "cancel", 0);
    hit_add(A_BT_STOP, 0, 0, 133, 404, 194, 44);
}

static const char *bluetooth_state(const bt_audio_info_t *bt)
{
    if (bt->mode == BT_AUDIO_OFF) return "off";
    if (bt->state == BT_AUDIO_ERROR) return "unavailable";
    if (bt->state == BT_AUDIO_STARTING || bt->state == BT_AUDIO_CONNECTING) return "connecting...";
    if (bt->mode == BT_AUDIO_RECEIVE) return "receiving from phone";
    if (bt->state == BT_AUDIO_CONNECTED || bt->state == BT_AUDIO_STREAMING) return "sending to headphones";
    return "scanning for headphones";
}

static void bluetooth_row(sgl_surf_t *s, sgl_area_t *a, int y, const char *title, const char *sub, int action)
{
    ui_text_clip(s, a, 20, y + 9, 34, F(26), C_WHITE, title, 0, 395);
    if (sub) ui_text_clip(s, a, 20, y + 45, 21, F(15), C_GRAY, sub, 0, 395);
    if (action != A_NONE) {
        ui_icon_chevron_right(s, a, 432, y + 28, 9, 18, C_GRAY);
        hit_add(action, 0, 0, 0, y, 460, 78);
    }
}

void pg_bluetooth_settings(sgl_surf_t *s, sgl_area_t *a)
{
    bt_audio_info_t bt;
    bt_audio_info(&bt);
    const bool sending = bt.mode == BT_AUDIO_SEND && bt.state != BT_AUDIO_ERROR;
    const bool connected = sending && (bt.state == BT_AUDIO_CONNECTED || bt.state == BT_AUDIO_STREAMING);
    const int peers = sending && !connected ? bt.peer_count : 0;
    const int top = 92, content = 78 * (sending && !connected ? 4 : 3) + peers * 64;
    const int scroll = app_scroll_clamp(top, 460, content);
    int y = top - scroll;
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "bluetooth");
    ui_clip(0, top, 460, 460 - top);
    hit_clip_set(top, 460);
    bluetooth_row(s, a, y, "bluetooth", bluetooth_state(&bt), A_NONE);
    toggle(s, a, 344, y + 22, bt.mode != BT_AUDIO_OFF);
    hit_add(bt.mode == BT_AUDIO_OFF ? A_BT_SEND : A_BT_STOP, 0, 0, 0, y, 460, 78);
    y += 78;
    if (connected) {
        char connection[75];
        snprintf(connection, sizeof(connection), "%s · %s",
                 bt.device[0] ? bt.device : "connected", bt_codec_label(bt.codec));
        bluetooth_row(s, a, y, "send to headphones", connection, A_GO_MUSIC);
    } else {
        bluetooth_row(s, a, y, "send to headphones",
                      sending ? "choose a device in pairing mode" : "scan for a device", sending ? A_NONE : A_BT_SEND);
    }
    y += 78;
    for (int i = 0; i < peers; ++i, y += 64) {
        if (y + 64 <= top || y >= 460) continue;
        if (app_pressed_is(A_BT_PEER, i)) ui_fill(s, a, 0, y, 460, 64, C_ROW);
        ui_text_clip(s, a, 36, y, 64, F(22), C_WHITE, bt.peers[i], 0, 388);
        hit_add(A_BT_PEER, i, 0, 0, y, 460, 64);
    }
    if (sending && !connected) {
        bluetooth_row(s, a, y, "scan again", "put your headphones in pairing mode", A_BT_SCAN);
        y += 78;
    }
    bluetooth_row(s, a, y, "receive mode", "phone → this player", A_BT_RECEIVE);
    ui_clip_off();
    hit_clip_set(0, 460);
    scrollbar(s, a, top, 460, content, scroll);
}
#endif
/* ================================================================= FILES */
static void draw_file_row(sgl_surf_t *s, sgl_area_t *a, const fsnode *n, int y,
                          bool on, bool current, int action, intptr_t id, intptr_t argument)
{
    if (on || current) ui_fill(s, a, 0, y, 460, FILE_ROW_HEIGHT, C_ROW);
    else if (app_pressed_is(action, id)) {
        ui_fill_alpha(s, a, 0, y, 460, FILE_ROW_HEIGHT, C_WHITE, 34);
    }

    if (n->kind == 1) ui_icon_folder(s, a, 21, y + 26, ui_accent());
    else if (n->kind == 0 && n->track >= 0) ui_icon_note(s, a, 21, y + 22, 24, ui_accent());
    else ui_icon_file(s, a, 21, y + 26, sgl_rgb(119, 119, 119));

    ui_text_clip(s, a, 64, y + 11, 32, F(24), current ? ui_accent() : C_WHITE, n->name, 0.0f, 320);
    ui_text(s, a, 64, y + 43, 20, F(15), C_GRAY, n->meta, 0.0f);
    if (action == A_FILE && M.sel_mode) {
        if (on) ui_fill(s, a, 408, y + 21, 32, 32, ui_accent());
        ui_frame(s, a, 408, y + 21, 32, 32, 3, on ? ui_accent() : C_BOX);
    }
    hit_add(action, id, argument, 0, y, 460, FILE_ROW_HEIGHT);
}

#ifdef SGL_PLAYER_LOCAL_BACKEND
static void music_folders(sgl_surf_t *s, sgl_area_t *a, int group, int top)
{
    const bool inside = group >= 0;
    if (inside) {
        ui_text_clip(s, a, 20, top, 34, F(24), C_WHITE, local_music_folder_name(group), 0, 420);
        top += 34;
    }
    const int count = inside ? local_music_folder_track_count(group) : local_music_folder_count();
    const int content = count * FILE_ROW_HEIGHT;
    const int scroll = app_scroll_rows(top, 460, content, FILE_ROW_HEIGHT, 0);
    if (!count) ui_text_center(s, a, 230, 203, 36, F(22), C_GRAY,
        local_library_scanning() ? "Scanning TF card" : "No music folders", 0.0f);
    hit_clip_set(top, 460);
    ui_clip(0, top, 460, 460 - top);
    for (int i = scroll / FILE_ROW_HEIGHT; i < count; ++i) {
        const int y = top + i * FILE_ROW_HEIGHT - scroll;
        if (y >= 460) break;
        if (!app_collecting_hits() && (y > a->y2 || y + FILE_ROW_HEIGHT <= a->y1)) continue;
        if (inside) {
            const fsnode *n = local_music_folder_track_at(group, i);
            if (n) draw_file_row(s, a, n, y, false, pl_is_current_track(n->track),
                                 A_TRACK, n->track, PL_TRACKS_FOLDER);
        } else {
            fsnode n = { .kind = 1, .track = -1 };
            snprintf(n.name, sizeof(n.name), "%s", local_music_folder_name(i));
            strcpy(n.meta, "folder");
            draw_file_row(s, a, &n, y, false, false, A_MUSIC_FOLDER, i, 0);
        }
    }
    ui_clip_off();
    scrollbar(s, a, top, 460, content, scroll);
}
#endif

void pg_files(sgl_surf_t *s, sgl_area_t *a)
{
    fsnode *dir = fs_cur();
    int count = dir->nkids;
    const int top = 92;
    bool read_error = false;
#ifdef SGL_PLAYER_LOCAL_BACKEND
    const local_file_state_t files = local_file_state();
    count = files.count;
    read_error = files.error;
#endif
    int nsel = fs_sel_count();
    int bottom = nsel ? 380 : 460;
    int content = count * FILE_ROW_HEIGHT + (read_error && count ? 44 : 0);
    int scroll = app_scroll_clamp(top, bottom, content);

    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, (M.path_n > 0) ? dir->name : "files");
    hit_clip_set(top, bottom);
    ui_clip(0, top, 460, bottom - top);

#ifdef SGL_PLAYER_LIVE_BACKEND
    if (count == 0) {
        const char *empty = "no files available";
#ifdef SGL_PLAYER_LOCAL_BACKEND
        if (files.more) empty = "Loading folder";
        if (read_error) empty = "Could not read folder";
#endif
        ui_text_center(s, a, 230, 192, 48, F(22), C_GRAY, empty, 0.0f);
    }
#endif

    if (nsel) {
        char b[24];
        snprintf(b, sizeof(b), "%d selected", nsel);
        ui_text_right(s, a, 440, 42, 20, F(16), ui_accent(), b, 0.0f);
    }

    for (int i = scroll / FILE_ROW_HEIGHT; i < count; i++) {
        int y = top + i * FILE_ROW_HEIGHT - scroll;
        if (y >= bottom) break;
        if (!app_collecting_hits() && (y > a->y2 || y + FILE_ROW_HEIGHT <= a->y1)) continue;
        const fsnode *n;
#ifdef SGL_PLAYER_LOCAL_BACKEND
        n = local_file_at(i);
#else
        n = dir->kids[i];
#endif
        if (!n) continue;
#ifdef SGL_PLAYER_LOCAL_BACKEND
        const intptr_t file_hit = i;
        const uint32_t file_revision = files.revision;
#else
        const intptr_t file_hit = (intptr_t)n;
        const uint32_t file_revision = 0;
#endif
        draw_file_row(s, a, n, y, fs_selected(n), false, A_FILE, file_hit, file_revision);
#ifndef SGL_PLAYER_LIVE_BACKEND
        hit_lp(A_FILE_LP);
#endif
    }

    if (read_error && count) {
        ui_text_center(s, a, 230, top + count * FILE_ROW_HEIGHT - scroll, 44,
                       F(16), C_GRAY, "Could not read all files", 0.0f);
    }
    ui_clip_off();
    if (nsel) {
        hit_clip_set(0, 460);
        ui_fill(s, a, 0, 380, 460, 80, C_ROW);
        for (int i = 0; i < 3; i++) {
            int cx = 460 / 6 + i * 460 / 3;
            sgl_color_t c = (i == 2) ? ui_accent() : C_WHITE;

            if (i == 0) ui_icon_play(s, a, cx - 12, 394, 24, c);
            else if (i == 1) ui_icon_plus(s, a, cx, 404, 22, c);
            else ui_icon_cross(s, a, cx, 404, 18, c);
            ui_text_center(s, a, cx, 420, 20, F(14), c,
                           i == 0 ? "play" : i == 1 ? "add to playlist" : "delete", 0.0f);
        }
        hit_add(A_PLAY_SEL, 0, 0, 0, 380, 153, 80);
        hit_add(A_ADD, 0, 0, 153, 380, 154, 80);
        hit_add(A_DELETE, 0, 0, 307, 380, 153, 80);
    }
    scrollbar(s, a, top, bottom, content, scroll);
}

/* ==================================================================== EQ */
void pg_eq(sgl_surf_t *s, sgl_area_t *a)
{
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "equalizer");

    for (int i = 0; i < 4; i++) {
        int x = 20 + i * 106;
        bool on = (M.preset == i);

        if (on) ui_fill(s, a, x, 96, 96, 44, ui_accent());
        else ui_frame(s, a, x, 96, 96, 44, 2, C_BORDER);
        ui_text_center(s, a, x + 48, 96, 41, on ? &font20b : F(20),
                       on ? sgl_rgb(0, 0, 0) : C_WHITE, PRE_NAME[i], 0.0f);
        hit_add(A_PRESET, i, 0, x, 96, 96, 44);
    }

    for (int i = 0; i < EQ_BANDS; i++) {
        int x = i * 92;
        int p = (M.eq[i] + 6) * 100 / 12;
        int fh = 236 * p / 100;
        char v[6];

        snprintf(v, sizeof(v), "%s%d", M.eq[i] > 0 ? "+" : "", M.eq[i]);
        ui_text_center(s, a, x + 46, 150, 23, F(18), C_GRAY, v, 0.0f);

        ui_fill(s, a, x + 32, 176, 28, 236, C_ROW);
        ui_fill(s, a, x + 32, 412 - fh, 28, fh, ui_accent());
        ui_fill(s, a, x + 16, 403 - fh, 60, 18, C_WHITE);

        ui_text_center(s, a, x + 46, 420, 21, F(16), C_GRAY, FQ[i], 0.0f);
        slider_add(SL_EQ0 + i, x, 176, 92, 236, 1);
    }
}

/* ============================================================== SETTINGS */
static void toggle(sgl_surf_t *s, sgl_area_t *a, int x, int y, bool on)
{
    if (on) ui_fill(s, a, x, y, 76, 34, ui_accent());
    ui_frame(s, a, x, y, 76, 34, 2, on ? ui_accent() : C_BOX);
    ui_fill(s, a, on ? x + 60 : x - 2, y - 6, 14, 44, C_WHITE);
}

void pg_settings(sgl_surf_t *s, sgl_area_t *a)
{
#if defined(SGL_PLAYER_LOCAL_BACKEND)
    const int top = 92, content = 78 * 6 + 112 * 2;
#elif defined(SGL_PLAYER_LIVE_BACKEND)
    const int top = 92, content = 78 * 3 + 112 * 2;
#else
    const int top = 92, content = 78 * 4 + 112 * 2;
#endif
    int scroll = app_scroll_clamp(top, 460, content);
    int y = top - scroll;
    char sub[24];

    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "settings");
    hit_clip_set(top, 460);
    ui_clip(0, top, 460, 460 - top);

#ifdef SGL_PLAYER_LOCAL_BACKEND
    bluetooth_row(s, a, y, "screen-off gestures",
                  corner_gesture_enabled() && corner_gesture_available() ? "on · double tap" : "off",
                  A_GO_CORNER_SETTINGS);
    y += 78;
    const bool letters = local_letter_index_enabled();
    ui_text(s, a, 20, y + 14, 34, &music_font26, C_WHITE, "letter index", 0);
    ui_text(s, a, 20, y + 47, 20, &music_font15, C_GRAY, letters ? "on" : "off", 0);
    toggle(s, a, 364, y + 22, letters);
    hit_add(A_LETTER_INDEX, 0, 0, 0, y, SCR_W, 78);
    y += 78;
#endif
    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "shuffle", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, M.shuffle ? "on" : "off", 0.0f);
    toggle(s, a, 344, y + 22, M.shuffle);
    hit_add(A_SHUF, 0, 0, 0, y, 460, 78);
    y += 78;

    pl_cycle_sleep_label(sub, sizeof(sub));
    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "sleep timer", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, sub, 0.0f);
    hit_add(A_SLEEP, 0, 0, 0, y, 460, 78);
    y += 78;

    {
        int p = (M.brightness - 30) * 100 / 70;

        snprintf(sub, sizeof(sub), "%d%%", M.brightness);
        ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "brightness", 0.0f);
        ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, sub, 0.0f);
        ui_fill(s, a, 20, y + 82, 420, 4, C_TRACK);
        ui_fill(s, a, 20, y + 82, 420 * p / 100, 4, ui_accent());
        ui_fill(s, a, 20 + 420 * p / 100 - 6, y + 66, 12, 36, C_WHITE);
        slider_add(SL_BR, 20, y + 64, 420, 40, 0);
        y += 112;
    }

#if defined(SGL_PLAYER_LOCAL_BACKEND)
    bt_audio_info_t bt;
    bt_audio_info(&bt);
    bluetooth_row(s, a, y, "bluetooth", bluetooth_state(&bt), A_GO_BT_SETTINGS);
    y += 78;

    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "side buttons", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, local_key_mode() ? "previous / next" : "volume + / -", 0.0f);
    ui_icon_chevron_right(s, a, 432, y + 28, 9, 18, C_GRAY);
    hit_add(A_KEY_MODE, 0, 0, 0, y, 460, 78);
    y += 78;
#elif defined(SGL_PLAYER_LIVE_BACKEND)
    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "device settings", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, "Wi-Fi, Bluetooth, USB", 0.0f);
    ui_icon_chevron_right(s, a, 432, y + 28, 9, 18, C_GRAY);
    hit_add(A_DEVICE_SETTINGS, 0, 0, 0, y, 460, 78);
    y += 78;
#else
    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "equalizer", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, pl_preset_name(M.preset), 0.0f);
    ui_icon_chevron_right(s, a, 432, y + 28, 9, 18, C_GRAY);
    hit_add(A_GO_EQ, 0, 0, 0, y, 460, 78);
    y += 78;

    ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "demo tone", 0.0f);
    ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, M.tone ? "on" : "off", 0.0f);
    toggle(s, a, 344, y + 22, M.tone);
    hit_add(A_TONE, 0, 0, 0, y, 460, 78);
    y += 78;
#endif

    ui_text(s, a, 20, y + 24, 34, F(26), C_WHITE, "accent colour", 0.0f);
    for (int i = 0; i < 4; i++) {
        int rgb = pl_accent_rgb(i);
        int cx = 20 + i * 58;
        sgl_color_t c = sgl_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);

        if (M.accent == i) ui_frame(s, a, cx - 6, y + 46, 56, 56, 3, C_WHITE);
        ui_fill(s, a, cx, y + 52, 44, 44, c);
        hit_add(A_ACCENT, i, 0, cx - 6, y + 46, 56, 56);
    }
    ui_clip_off();
    scrollbar(s, a, top, 460, content, scroll);
}

/* ======================================================== PLAYBACK (ZUNE) */
static void pb_section(sgl_surf_t *s, sgl_area_t *a, int y, int top, const char *title)
{
    if (y + 44 <= top || y >= 460) return;
    if (!app_collecting_hits() && (y > a->y2 || y + 44 <= a->y1)) return;
    ui_text(s, a, 20, y + 14, 24, F(20), ui_accent(), title, 0.0f);
}

static void pb_chip(sgl_surf_t *s, sgl_area_t *a, int x, int y, int w, int h,
                    const char *label, bool active, int act, intptr_t arg)
{
    if (active) ui_fill(s, a, x, y, w, h, ui_accent());
    else ui_frame(s, a, x, y, w, h, 2, C_BORDER);
    ui_text_center(s, a, x + w / 2, y, h - 2, active ? &font20b : F(20),
                   active ? sgl_rgb(0, 0, 0) : C_WHITE, label, 0.0f);
    hit_add(act, arg, 0, x, y, w, h);
}

static void pb_row_header(sgl_surf_t *s, sgl_area_t *a, int y,
                          const char *title, const char *sub)
{
    ui_text(s, a, 20, y + 10, 34, F(26), C_WHITE, title, 0.0f);
    if (sub && sub[0]) ui_text(s, a, 20, y + 43, 20, F(15), C_GRAY, sub, 0.0f);
}

void pg_playback(sgl_surf_t *s, sgl_area_t *a)
{
    static const char *const gain_chips[PB_GAIN_COUNT] = {"0.5V", "1.0V", "1.4V", "1.7V", "2.0V"};
    static const char *const gain_desc[PB_GAIN_COUNT] = {
        "0.5 Vrms · low power (default)",
        "1.0 Vrms · 32 ohm standard",
        "1.41 Vrms · full load range",
        "1.73 Vrms · high impedance 600+ ohm",
        "2.0 Vrms · line out (600+ ohm)",
    };
    static const char *const filter_chips[PB_FILTER_COUNT] = {"F-LL", "F-PC", "S-LL", "S-PC", "NOS"};
    static const char *const filter_desc[PB_FILTER_COUNT] = {
        "fast roll-off · low latency",
        "fast roll-off · phase compensated",
        "slow roll-off · low latency",
        "slow roll-off · phase compensated",
        "NOS · non-oversampling emulation",
    };
    static const char *const ramp_chips[PB_RAMP_COUNT] = {"instant", "soft", "zero-x"};
    static const char *const ramp_desc[PB_RAMP_COUNT] = {
        "instant step · fastest response",
        "soft ramp · smooth volume glide",
        "soft ramp + zero-crossing",
    };

    const int top = 92;
    const int content = 44 + 122 + 116 + 44 + 122 + 78 + 44 + 116 + 116 + 116 + 112 + 112 + 78 + 84;
    const int scroll = app_scroll_clamp(top, 460, content);
    int y = top - scroll;
    char sub[48];

    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "playback");
    hit_clip_set(top, 460);
    ui_clip(0, top, 460, 460 - top);

    /* ---- Section 1: output & amp ---- */
    pb_section(s, a, y, top, "output & amp");
    y += 44;

    if (y + 122 > top && y < 460) {
        const int g = M.pb.output_level < PB_GAIN_COUNT ? M.pb.output_level : 0;
        pb_row_header(s, a, y, "headphone gain", gain_desc[g]);
        for (int i = 0; i < PB_GAIN_COUNT; i++) {
            pb_chip(s, a, 20 + i * 85, y + 72, 78, 40, gain_chips[i], g == i, A_PB_GAIN, i);
        }
    }
    y += 122;

    if (y + 116 > top && y < 460) {
        const int amp = M.pb.amp_class == PB_AMP_CLASS_AB ? 1 : 0;
        pb_row_header(s, a, y, "amp power",
                      amp ? "class ab · fixed high rail" : "class h · adaptive power");
        pb_chip(s, a, 20,  y + 70, 204, 40, "class h",  amp == 0, A_PB_AMP, PB_AMP_CLASS_H);
        pb_chip(s, a, 236, y + 70, 204, 40, "class ab", amp == 1, A_PB_AMP, PB_AMP_CLASS_AB);
    }
    y += 116;

    /* ---- Section 2: dac filter ---- */
    pb_section(s, a, y, top, "dac filter");
    y += 44;

    if (y + 122 > top && y < 460) {
        const int f = M.pb.dac_filter < PB_FILTER_COUNT ? M.pb.dac_filter : 0;
        pb_row_header(s, a, y, "oversampling", filter_desc[f]);
        for (int i = 0; i < PB_FILTER_COUNT; i++) {
            pb_chip(s, a, 20 + i * 85, y + 72, 78, 40, filter_chips[i], f == i, A_PB_FILTER, i);
        }
    }
    y += 122;

    if (y + 78 > top && y < 460) {
        ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "dc high-pass", 0.0f);
        ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY,
                M.pb.high_pass ? "on · blocks dc offset" : "off · direct dc path", 0.0f);
        toggle(s, a, 344, y + 22, M.pb.high_pass != 0);
        hit_add(A_PB_HPF, 0, 0, 0, y, 460, 78);
    }
    y += 78;

    /* ---- Section 3: volume & balance ---- */
    pb_section(s, a, y, top, "volume & balance");
    y += 44;

    if (y + 116 > top && y < 460) {
        const int bal = M.pb.balance_half_db;
        const int mag = bal < 0 ? -bal : bal;
        if (bal == 0) {
            snprintf(sub, sizeof(sub), "center · 0.0 dB");
        } else {
            snprintf(sub, sizeof(sub), "%s +%d.%d dB",
                     bal < 0 ? "left" : "right", mag / 2, (mag & 1) ? 5 : 0);
        }
        pb_row_header(s, a, y, "channel balance", sub);
        if (bal != 0) {
            ui_text_right(s, a, 440, y + 18, 24, F(18), ui_accent(), "center", 0.0f);
            hit_add(A_PB_BAL_RESET, 0, 0, 340, y + 6, 108, 48);
        }
        const int cx = 230;
        const int tx = 20 + (bal + PB_BALANCE_MAX_HALF_DB) * 420 / (2 * PB_BALANCE_MAX_HALF_DB);
        ui_fill(s, a, 20, y + 84, 420, 4, C_TRACK);
        ui_fill(s, a, cx - 1, y + 76, 2, 20, C_GRAY);
        if (tx < cx) ui_fill(s, a, tx, y + 84, cx - tx, 4, ui_accent());
        else if (tx > cx) ui_fill(s, a, cx, y + 84, tx - cx, 4, ui_accent());
        ui_fill(s, a, tx - 6, y + 68, 12, 36, C_WHITE);
        slider_add(SL_BAL, 20, y + 66, 420, 40, 0);
    }
    y += 116;

    if (y + 116 > top && y < 460) {
        const int cv = M.pb.volume_curve == PB_CURVE_SOFT ? 1 : 0;
        pb_row_header(s, a, y, "volume curve",
                      cv ? "soft · 50% at -32 dB (fine low end)" : "standard · 50% at -18 dB");
        pb_chip(s, a, 20,  y + 70, 204, 40, "standard", cv == 0, A_PB_CURVE, PB_CURVE_STANDARD);
        pb_chip(s, a, 236, y + 70, 204, 40, "soft",     cv == 1, A_PB_CURVE, PB_CURVE_SOFT);
    }
    y += 116;

    if (y + 116 > top && y < 460) {
        const int rm = M.pb.volume_ramp < PB_RAMP_COUNT ? M.pb.volume_ramp : PB_RAMP_SOFT;
        pb_row_header(s, a, y, "volume ramp", ramp_desc[rm]);
        for (int i = 0; i < PB_RAMP_COUNT; i++) {
            pb_chip(s, a, 20 + i * 143, y + 70, 134, 40, ramp_chips[i], rm == i, A_PB_RAMP, i);
        }
    }
    y += 116;

    if (y + 112 > top && y < 460) {
        const int mx = sgl_clamp((int)M.pb.max_volume, PB_VOL_MAX_MIN_PCT, 100);
        const int p = (mx - PB_VOL_MAX_MIN_PCT) * 100 / (100 - PB_VOL_MAX_MIN_PCT);
        if (mx == 100) snprintf(sub, sizeof(sub), "100%% · full scale");
        else snprintf(sub, sizeof(sub), "%d%% · ceiling", mx);
        ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "max volume", 0.0f);
        ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, sub, 0.0f);
        ui_fill(s, a, 20, y + 82, 420, 4, C_TRACK);
        ui_fill(s, a, 20, y + 82, 420 * p / 100, 4, ui_accent());
        ui_fill(s, a, 20 + 420 * p / 100 - 6, y + 66, 12, 36, C_WHITE);
        slider_add(SL_VOL_MAX, 20, y + 64, 420, 40, 0);
    }
    y += 112;

    if (y + 112 > top && y < 460) {
        const int mn = sgl_clamp((int)M.pb.min_volume, 0, PB_VOL_MIN_MAX_PCT);
        const int p = mn * 100 / PB_VOL_MIN_MAX_PCT;
        if (mn == 0) snprintf(sub, sizeof(sub), "0%% · off");
        else snprintf(sub, sizeof(sub), "%d%% · floor", mn);
        ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "min volume", 0.0f);
        ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY, sub, 0.0f);
        ui_fill(s, a, 20, y + 82, 420, 4, C_TRACK);
        ui_fill(s, a, 20, y + 82, 420 * p / 100, 4, ui_accent());
        ui_fill(s, a, 20 + 420 * p / 100 - 6, y + 66, 12, 36, C_WHITE);
        slider_add(SL_VOL_MIN, 20, y + 64, 420, 40, 0);
    }
    y += 112;

    if (y + 78 > top && y < 460) {
        ui_text(s, a, 20, y + 14, 34, F(26), C_WHITE, "auto mute", 0.0f);
        ui_text(s, a, 20, y + 47, 20, F(15), C_GRAY,
                M.pb.auto_mute ? "on · quiet idle floor" : "off · continuous output", 0.0f);
        toggle(s, a, 344, y + 22, M.pb.auto_mute != 0);
        hit_add(A_PB_AMUTE, 0, 0, 0, y, 460, 78);
    }
    y += 78;

    if (y + 84 > top && y < 460) {
        ui_frame(s, a, 20, y + 18, 420, 44, 2, C_WHITE);
        ui_text_center(s, a, 230, y + 18, 42, F(20), C_WHITE, "reset defaults", 0.0f);
        hit_add(A_PB_RESET, 0, 0, 20, y + 18, 420, 44);
    }

    ui_clip_off();
    hit_clip_set(0, 460);
    scrollbar(s, a, top, 460, content, scroll);
}

/* ================================================================== HUD */
#ifdef SGL_PLAYER_LOCAL_BACKEND
void pg_corner_settings(sgl_surf_t *s, sgl_area_t *a)
{
    static const char *const corners[] = {"Top left", "Top right", "Bottom left", "Bottom right"};
    static const char *const actions[] = {"previous", "next", "play / pause", "unassigned"};
    const bool available = corner_gesture_available();
    const bool trained = corner_gesture_trained();
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    status_bar(s, a);
    header(s, a, "corner gestures");
    ui_text(s, a, 20, 108, 28, F(21), C_WHITE, "Double-tap a corner with the screen off.", 0);
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(corners); ++i) {
        const int y = 143 + i * 29;
        ui_text(s, a, 20, y, 24, F(17), C_GRAY, corners[i], 0);
        ui_text(s, a, 162, y, 24, F(17), C_SUB, actions[i], 0);
    }

    ui_fill(s, a, 20, 276, 420, 1, C_TRACK);
    ui_text(s, a, 20, 290, 30, F(24), C_WHITE, "screen-off control", 0);
    ui_text(s, a, 20, 324, 24, F(16), C_GRAY,
            !available ? "motion or touch unavailable" : trained ? "learned profile" : "learning required", 0);
    toggle(s, a, 344, 302, available && corner_gesture_enabled());
    if (available) {
        hit_add(A_CORNER_TOGGLE, 0, 0, 0, 276, 460, 77);
        ui_fill(s, a, 20, 371, 420, 48, ui_accent());
        ui_text_center(s, a, 230, 371, 48, F(21), BLACK, "learn & adjust", 0);
        hit_add(A_CORNER_LEARN, 0, 0, 20, 371, 420, 48);
    }
}

void pg_corner_learn(sgl_surf_t *s, sgl_area_t *a, bool learning)
{
    static const char *const names[CORNER_COUNT] = {"previous", "next", "play / pause", "unassigned"};
    enum { RESIZE_TOUCH_W = 172, RESIZE_TOUCH_H = 180 };
    const bool done = learning && corner_gesture_learning_done();
    const bool available = corner_gesture_available();
    ui_fill(s, a, 0, 0, 460, 460, BLACK);
    for (unsigned i = 0; i < SGL_ARRAY_SIZE(names); ++i) {
        const corner_id_t corner = (corner_id_t)(CORNER_TOP_LEFT + i);
        const bool right = (i % 2) != 0;
        const bool bottom = i >= 2;
        const int label_x = right ? 384 : 76;
        const bool assigned = i < CORNER_ACTIVE_COUNT;
        const bool selected = app_pressed_is(A_CORNER_RESIZE, corner);
        const unsigned count = learning ? corner_gesture_samples(corner) : 0;
        const int radius = app_corner_preview_radius(corner);
        const int intensity = selected ? 184 : 128 + 14 * count;
        const sgl_color_t fill = assigned || selected ? sgl_color_mixer(ui_accent(), BLACK, intensity) : C_TRACK;
        ui_circle(s, a, right ? SCR_W - 1 : 0, bottom ? SCR_H - 1 : 0, radius, fill);
        ui_text_center(s, a, label_x, bottom ? 326 : 88, 24, F(16),
                       assigned || selected ? C_WHITE : C_GRAY, names[i], 0);
        char detail[24];
        if (learning && assigned)
            snprintf(detail, sizeof(detail), "%u / %u · %d px", count, (unsigned)CORNER_SAMPLE_COUNT, radius);
        else
            snprintf(detail, sizeof(detail), "%d px", radius);
        ui_text_center(s, a, label_x, bottom ? 354 : 114, 23, F(15), selected ? C_WHITE : C_SUB, detail, 0);
        hit_add(A_CORNER_RESIZE, corner, 0, right ? SCR_W - RESIZE_TOUCH_W : 0,
                bottom ? SCR_H - RESIZE_TOUCH_H : 0, RESIZE_TOUCH_W, RESIZE_TOUCH_H);
    }
    ui_text_center(s, a, 230, 185, 38, F(27), done ? ui_accent() : C_WHITE,
                   !learning ? "drag a corner label" : done ? "learning complete" :
                   available ? "double-tap each corner" : "motion unavailable", 0);
    ui_text_center(s, a, 230, 227, 26, F(16), C_GRAY,
                   !learning || done ? "inward enlarges · outward shrinks" :
                   "three pairs per corner · drag labels to resize", 0);
    ui_frame(s, a, 172, 270, 116, 44, 2, C_BOX);
    ui_text_center(s, a, 230, 270, 44, F(18), C_WHITE, !learning || done ? "done" : "exit", 0);
    hit_add(A_BACK, 0, 0, 172, 270, 116, 44);
    if (available && (!learning || done)) {
        ui_text_center(s, a, 230, 322, 44, F(17), C_SUB, "learn again", 0);
        hit_add(A_CORNER_LEARN, 0, 0, 172, 322, 116, 44);
    }
}
#endif

/* Both number widths and the suffix fit here, including antialiased edges. */
const sgl_area_t volume_value_area = {18, 164, 255, 309};
const sgl_area_t volume_bars_area = {
    VOLUME_BAR_X, VOLUME_BAR_Y - 1, VOLUME_BAR_X + VOLUME_BAR_W - 1,
    VOLUME_BAR_Y + (VOL_MAX - 1) * VOLUME_BAR_PITCH + VOLUME_BAR_H,
};

void pg_volume_controls(sgl_surf_t *s, sgl_area_t *a)
{
    if (a->x1 <= volume_value_area.x2 && a->y1 <= volume_value_area.y2 &&
        a->y2 >= volume_value_area.y1) {
        char num[4];
        snprintf(num, sizeof(num), "%d", M.volume);
        const int base = ui_baseline(138, 170, &font170d);
        ui_text_baseline(s, a, 20, base, &font170d, C_WHITE, num, -8.0f);
        const int nw = ui_text_width(&font170d, num, -8.0f);
        ui_text_baseline(s, a, 20 + nw + 14, base, F(28), C_GRAY, "/20", 0.0f);
    }

    if (a->x2 >= volume_bars_area.x1) {
        const sgl_color_t on = ui_accent(), off = sgl_rgb(85, 85, 85);
        for (int i = 0; i < VOL_MAX; i++) {
            const int y = VOLUME_BAR_Y + i * VOLUME_BAR_PITCH;
            if (y > a->y2) break;
            if (y + VOLUME_BAR_H <= a->y1) continue;
            ui_fill(s, a, VOLUME_BAR_X, y, VOLUME_BAR_W, VOLUME_BAR_H, i >= VOL_MAX - M.volume ? on : off);
        }
    }
}

void pg_volume(sgl_surf_t *s, sgl_area_t *a)
{
    ui_fill_alpha(s, a, 0, 0, 460, 460, BLACK, 222);
    ui_text(s, a, 28, 112, 26, F(20), sgl_rgb(189, 189, 189), "volume", 0.0f);
    ui_text(s, a, 28, 417, 22, F(15), C_GRAY, "drag the bar", 0.0f);
#if defined(ESP_PLATFORM)
    if (ui_rgb888_active(s)) panel_volume_backdrop(s, a, false);
#endif
    pg_volume_controls(s, a);

    hit_add(A_HUD_CLOSE, 0, 0, 0, 0, 460, 460);
    slider_add(SL_VOL, 360, 56, 80, 370, 1);
}

void pg_dialog(sgl_surf_t *s, sgl_area_t *a, int items)
{
    char line[32];

    ui_fill_alpha(s, a, 0, 0, 460, 460, BLACK, 222);
    hit_add(A_DISMISS, 0, 0, 0, 0, 460, 460);

    ui_text(s, a, 20, 80, 22, F(16), ui_accent(), "confirm", 0.0f);
    ui_text(s, a, 20, 100, 57, F(52), C_WHITE, "delete", -1.5f);
    snprintf(line, sizeof(line), "%d item%s?", items, items > 1 ? "s" : "");
    ui_text(s, a, 20, 157, 57, F(52), C_WHITE, line, -1.5f);
    ui_text(s, a, 20, 250, 26, F(18), C_GRAY,
            "they will be removed from this player", 0.0f);

    ui_fill(s, a, 20, 372, 204, 64, ui_accent());
    ui_text_center(s, a, 122, 372, 60, &font22b, sgl_rgb(0, 0, 0), "delete", 0.0f);
    ui_frame(s, a, 236, 372, 204, 64, 2, C_WHITE);
    ui_text_center(s, a, 338, 372, 60, &font22b, C_WHITE, "cancel", 0.0f);

    hit_add(A_DLG_YES, 0, 0, 20, 372, 204, 64);
    hit_add(A_DLG_NO, 0, 0, 236, 372, 204, 64);
}

void pg_toast(sgl_surf_t *s, sgl_area_t *a, const char *text)
{
    int tw = ui_text_width(F(18), text, 0.0f);
    int w = tw + 36, x = (460 - w) / 2;

    ui_fill(s, a, x, 401, w, 35, C_WHITE);
    ui_text(s, a, x + 18, 401, 30, F(18), sgl_rgb(0, 0, 0), text, 0.0f);
}




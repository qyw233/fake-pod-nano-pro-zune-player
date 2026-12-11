/*
 * tour.c - scripted finger sessions.
 *
 * Every step is a real gesture fed through app_input_*(), the same entry points
 * the mouse and the ESP32 touch panel use, so the tour exercises the product
 * code paths rather than a back door.  A snapshot is written once the previous
 * step has settled (a page transition takes 280 ms).
 */
#include "tour.h"

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "model.h"

void sgl_port_save_bmp(const char *path);

typedef struct {
    unsigned char  kind;
    short          x0, y0, x1, y1;
    unsigned short dur;
    const char    *name;
} tstep_t;

enum { T_TAP, T_SWIPE, T_LONG, T_WAIT };

/* the whole session: library -> now playing -> files -> settings */
static const tstep_t S_MAIN[] = {
    { T_TAP,   120, 160, 120, 160,  70, "01_home_music" },
    { T_TAP,   290,  55, 290,  55,  70, "01b_tab_albums" },
    { T_SWIPE,  60,  55, 240,  55, 200, "01c_swipe_back_songs" },
    { T_SWIPE, 240, 340, 240, 150, 200, "02_music_scroll" },
    { T_TAP,   200, 300, 200, 300,  70, "03_music_play_row" },
    { T_WAIT,    0,   0,   0,   0, 420, "04_now_playing" },
    { T_TAP,   240, 200, 240, 200,  70, "05_np_controls" },
    { T_SWIPE, 100, 438, 330, 438, 300, "06_np_seek" },
    { T_TAP,   384, 232, 384, 232,  70, "07_np_next" },
    { T_TAP,   420,  52, 420,  52,  70, "08_np_to_library" },
    { T_TAP,    36,  58,  36,  58,  70, "09_music_back_to_np" },
    { T_SWIPE, 240, 350, 240, 150, 220, "10_np_lyrics" },
    { T_SWIPE, 240, 150, 240, 350, 220, "11_lyrics_close" },
    { T_TAP,   410,  12, 410,  12,  70, "12_np_volume" },
    { T_SWIPE, 400, 300, 400, 120, 260, "13_volume_drag" },
    { T_TAP,   240, 430, 240, 430,  70, "14_volume_close" },
    { T_SWIPE, 400, 300, 400, 160, 260, "15_np_edge_volume" },
    { T_TAP,   240, 240, 240, 240,  70, "15b_hud_close" },
    { T_SWIPE, 240, 200, 240, 340, 220, "16_np_swipe_down" },
    { T_TAP,    36,  58,  36,  58,  70, "17_music_back_home" },
    { T_SWIPE, 240, 400, 240,  60, 260, "18_home_scroll" },
    { T_TAP,   120, 330, 120, 330,  70, "19_home_files" },
    { T_TAP,   100, 130, 100, 130,  70, "20_files_music" },
    { T_TAP,   100, 130, 100, 130,  70, "21_files_neon_harbor" },
    { T_TAP,   100, 130, 100, 130,  70, "22_files_afterglow" },
    { T_LONG,  100, 110, 100, 110, 620, "23_files_longpress" },
    { T_TAP,   100, 260, 100, 260,  70, "24_files_second_item" },
    { T_TAP,   380, 420, 380, 420,  70, "25_files_delete" },
    { T_TAP,   122, 404, 122, 404,  70, "26_dialog_confirm" },
    { T_TAP,    36,  58,  36,  58,  70, "27_back_artist" },
    { T_TAP,    36,  58,  36,  58,  70, "28_back_artists" },
    { T_TAP,    36,  58,  36,  58,  70, "29_back_root" },
    { T_TAP,    36,  58,  36,  58,  70, "30_back_home" },
    { T_TAP,   140, 410, 140, 410,  70, "31_home_settings" },
    { T_TAP,   200, 130, 200, 130,  70, "32_settings_shuffle" },
    { T_TAP,   200, 210, 200, 210,  70, "33_settings_sleep" },
    { T_SWIPE, 240, 380, 240, 180, 220, "34_settings_scroll" },
    { T_TAP,   120, 400, 120, 400,  70, "35_settings_accent" },
    { T_TAP,   150, 230, 150, 230,  70, "36_settings_equalizer" },
    { T_TAP,   260, 118, 260, 118,  70, "37_eq_jazz" },
    { T_SWIPE,  60, 300,  60, 200, 220, "38_eq_band" },
    { T_TAP,    30,  58,  30,  58,  70, "39_eq_back" },
    { T_WAIT,    0,   0,   0,   0, 420, "40_settled" },
};

/* library browsing: tabs, album detail, play all, artist detail, swipe back */
static const tstep_t S_LIB[] = {
    { T_TAP,   120, 160, 120, 160,  70, "01_home_music" },
    { T_SWIPE, 240,  80,  60,  80, 200, "02_swipe_to_albums" },
    { T_TAP,   340, 200, 340, 200,  70, "03_open_album" },
    { T_TAP,   160, 250, 160, 250,  70, "04_play_row" },
    { T_WAIT,    0,   0,   0,   0, 420, "05_now_playing" },
    { T_SWIPE, 240, 200, 240, 340, 220, "06_back_to_album" },
    { T_TAP,   200, 176, 200, 176,  70, "06b_play_all" },
    { T_WAIT,    0,   0,   0,   0, 420, "06c_now_playing" },
    { T_SWIPE, 240, 200, 240, 340, 220, "06d_back_to_album" },
    { T_SWIPE, 100, 240, 330, 240, 220, "07_swipe_back_library" },
    { T_SWIPE, 240,  80,  60,  80, 200, "08_swipe_to_artists" },
    { T_TAP,   100, 270, 100, 270,  70, "09_open_artist" },
    { T_TAP,    80, 200,  80, 200,  70, "10_artist_album" },
    { T_SWIPE, 100, 300, 330, 300, 220, "11_back_to_artist" },
    { T_SWIPE, 100, 300, 330, 300, 220, "12_back_to_music" },
    { T_SWIPE, 100,  80, 330,  80, 220, "13_tab_to_albums" },
    { T_SWIPE, 100,  80, 330,  80, 220, "14_tab_to_songs" },
    { T_SWIPE, 100, 300, 330, 300, 220, "15_back_home" },
    { T_WAIT,    0,   0,   0,   0, 420, "16_done" },
};

#define N_OF(a) (int)(sizeof(a) / sizeof((a)[0]))

static const tstep_t *s_steps;
static int         s_count;
static const char *s_prefix;
static unsigned    s_gap;
static int         s_i;
static unsigned    s_t0, s_next;
static int         s_phase;
static int         s_pending = -1;

static const char *view_name(int k)
{
    static const char *n[] = {
        "home", "music", "album", "artist", "now-playing", "files", "equalizer", "settings",
    };

    return (k >= 0 && k < 8) ? n[k] : "?";
}

static void snapshot(const char *name)
{
    char path[300], clean[96];
    int j = 0;

    snprintf(clean, sizeof(clean), "%s", name);
    for (int i = 0; clean[i] && j < (int)sizeof(clean) - 1; i++)
        if (clean[i] != '/') clean[j++] = clean[i];
    clean[j] = 0;
    snprintf(path, sizeof(path), "%s_%s.bmp", s_prefix, clean);
    sgl_port_save_bmp(path);
    printf("[tour] %-22s view=%-10s d=%d trk=%d play=%d t=%3ds sel=%d ui=%d "
           "vol=%d acc=%d sh=%d sl=%d br=%d pre=%s scroll=%d ram=%dKB\n",
           name, view_name(app_view_kind()), app_stack_depth(),
           cur_trk()->id, (int)pl_is_playing(), pl_position_ms() / 1000, fs_sel_count(),
           app_ui_flags(), M.volume, M.accent, (int)M.shuffle, M.sleep_min,
           M.brightness, pl_preset_name(M.preset), app_view_scroll(), app_asset_bytes() / 1024u);
    fflush(stdout);
}

void tour_start(int script, const char *prefix, uint32_t gap_ms)
{
    s_steps = (script == 1) ? S_LIB : S_MAIN;
    s_count = (script == 1) ? N_OF(S_LIB) : N_OF(S_MAIN);
    s_prefix = prefix;
    s_gap = gap_ms < 320 ? 320 : gap_ms;
    s_i = -1;
    s_phase = 0;
    s_pending = -1;
}

bool tour_poll(uint32_t now)
{
    const tstep_t *st;

    if (s_i < 0) {
        s_i = 0;
        s_next = now + 500;
        s_phase = 0;
    }
    if (s_i >= s_count) {
        if (s_pending >= 0) {
            snapshot(s_steps[s_pending].name);
            s_pending = -1;
        }
        return true;
    }
    st = &s_steps[s_i];

    if (s_phase == 0) {
        if (now < s_next) return false;
        if (s_pending >= 0) {
            snapshot(s_steps[s_pending].name);
            s_pending = -1;
        }
        s_t0 = now;
        if (st->kind == T_WAIT) {
            s_phase = 3;
            return false;
        }
        app_input_down(st->x0, st->y0);
        s_phase = 1;
        return false;
    }

    if (s_phase == 3) {
        if (now - s_t0 >= st->dur) {
            s_pending = s_i;
            s_i++;
            s_next = now + s_gap;
            s_phase = 0;
        }
        return false;
    }

    {
        unsigned dt = now - s_t0;

        if (st->kind == T_TAP || st->kind == T_LONG) {
            unsigned hold = (st->kind == T_LONG) ? 620u : 70u;

            if (dt >= hold) {
                app_input_up(st->x1, st->y1);
                s_pending = s_i;
                s_i++;
                s_next = now + s_gap;
                s_phase = 0;
            }
        } else {
            float t = (float)dt / (float)st->dur;
            int x, y;

            if (t > 1.0f) t = 1.0f;
            x = st->x0 + (int)((st->x1 - st->x0) * t);
            y = st->y0 + (int)((st->y1 - st->y0) * t);
            app_input_move(x, y);
            if (dt >= st->dur) {
                app_input_up(st->x1, st->y1);
                s_pending = s_i;
                s_i++;
                s_next = now + s_gap;
                s_phase = 0;
            }
        }
    }
    return false;
}

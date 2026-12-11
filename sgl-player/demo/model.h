/*
 * model.h - the player itself: library, queue, playback, settings and the
 * (mutable) file tree.  No drawing in here, no touch handling either: this is
 * the part that would talk to a real decoder on the ESP32.
 */
#ifndef MODEL_H
#define MODEL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ tracks */
typedef struct {
    int         id;
    const char *title;
    const char *artist;
    const char *album;
    int         dur;        /* seconds */
} trk_t;

#define TR_N 10
extern const trk_t TR[TR_N];

/* ------------------------------------------------------------------ albums */
typedef struct {
    const char *name;
    const char *artist;
    int         cover;      /* asset index 0..5 */
    int         id;
} album_t;

#define ALB_N 6
extern const album_t ALB[ALB_N];

/* ----------------------------------------------------------------- lyrics */
#define LY_N 10
extern const char *const LY[LY_N];

/* --------------------------------------------------------------- file tree */
#define FS_MAX_CHILD 16
typedef struct fsnode {
    char           name[40];
    char           meta[16];
    uint8_t        kind;        /* 0 = file, 1 = folder, 2 = locked item */
    int            track;       /* -1 when not playable */
    struct fsnode *kids[FS_MAX_CHILD];
    int            nkids;
} fsnode;

/* ------------------------------------------------------------------- state */
#define VOL_MAX   20
#define EQ_BANDS  5
#define PL_PATH_MAX  6

#ifndef SGL_PB_SETTINGS_DEFINED
#define SGL_PB_SETTINGS_DEFINED
enum {
    PB_GAIN_0V5 = 0,
    PB_GAIN_1V0 = 1,
    PB_GAIN_1V4 = 2,
    PB_GAIN_1V7 = 3,
    PB_GAIN_2V0 = 4,
    PB_GAIN_COUNT = 5,

    PB_AMP_CLASS_H = 0,
    PB_AMP_CLASS_AB = 1,
    PB_AMP_COUNT = 2,

    PB_FILTER_FAST_LL = 0,
    PB_FILTER_FAST_PC = 1,
    PB_FILTER_SLOW_LL = 2,
    PB_FILTER_SLOW_PC = 3,
    PB_FILTER_NOS = 4,
    PB_FILTER_COUNT = 5,

    PB_CURVE_STANDARD = 0,
    PB_CURVE_SOFT = 1,
    PB_CURVE_COUNT = 2,

    PB_RAMP_INSTANT = 0,
    PB_RAMP_SOFT = 1,
    PB_RAMP_ZERO_CROSS = 2,
    PB_RAMP_COUNT = 3,

    PB_BALANCE_MAX_HALF_DB = 12,
    PB_VOL_MIN_MAX_PCT = 40,
    PB_VOL_MAX_MIN_PCT = 20,
    PB_VOL_SPAN_MIN_PCT = 10,
};

typedef struct {
    uint8_t output_level;
    uint8_t amp_class;
    uint8_t dac_filter;
    uint8_t high_pass;
    int8_t  balance_half_db;
    uint8_t volume_curve;
    uint8_t volume_ramp;
    uint8_t min_volume;
    uint8_t max_volume;
    uint8_t auto_mute;
} cs43131_playback_settings_t;
typedef cs43131_playback_settings_t playback_settings_t;
#endif

typedef struct {
    /* settings */
    int   volume;
    bool  shuffle;
    int   repeat;           /* 0 off, 1 all, 2 one */
    int   sleep_min;        /* 0 / 15 / 30 / 60 */
    int   sleep_left_s;
    int   brightness;       /* 30..100 */
    int   accent;           /* index into the accent table */
    int   eq[EQ_BANDS];
    int   preset;           /* -1 = custom, else index into PRE */
    bool  tone;
    playback_settings_t pb;
    /* transient now-playing layers (owned by the view, kept here so the page
     * painter can read them without a second argument) */
    bool  c;                /* control layer   */
    bool  ly;               /* lyrics layer    */
    /* browsing */
    int   tab;              /* last Music category used from the main menu */
    fsnode *path[PL_PATH_MAX];
    int   path_n;
    fsnode *sel[FS_MAX_CHILD];
    int   nsel;
    bool  sel_mode;
    /* library */
    bool  alive[TR_N];
} model_t;

extern model_t M;

void model_init(void);

/* playback ---------------------------------------------------------------- */
typedef enum {
    PL_TRACKS_ALL,
    PL_TRACKS_ALBUM,
    PL_TRACKS_ARTIST,
    PL_TRACKS_FOLDER,
} pl_track_scope_t;

const trk_t  *trk(int id);
const trk_t  *cur_trk(void);
bool          trk_alive(int id);
bool          pl_is_current_track(int id);
void          pl_play_track(int id, pl_track_scope_t scope, int group);
void          pl_play_album(int album);
void          pl_play_selection(void);
void          pl_play_folder(void);                      /* everything playable in the open folder */
void          pl_toggle(void);
void          pl_next(int dir);
void          pl_prev_or_restart(void);
void          pl_seek_ms(int ms);
void          pl_set_volume(int v);
int           pl_position_ms(void);
int           pl_duration_ms(void);
bool          pl_is_playing(void);
int           pl_lyric_count(void);
int           pl_lyric_index(void);
const char   *pl_lyric_line(int index);
const char   *pl_lyric_trans(int index);
bool          pl_lyric_timing(int index, int *start_ms, int *end_ms);
void          pl_debug_set_state(int position_ms, bool playing);

/* settings ---------------------------------------------------------------- */
void pl_set_accent(int idx);
void pl_set_shuffle(bool shuffle);
int  pl_accent_rgb(int idx);                 /* 0xRRGGBB */
void pl_cycle_sleep(void);
const char *pl_sleep_label(void);
void pl_cycle_sleep_label(char *out, int n);
void pl_set_brightness(int pct);
void pl_set_eq(int band, int val);
void pl_apply_preset(int preset);
const char *pl_preset_name(int preset);
void pl_set_pb_gain(int level);
void pl_set_pb_amp(int amp_class);
void pl_set_pb_filter(int filter);
void pl_set_pb_high_pass(bool enabled);
void pl_set_pb_balance(int half_db);
void pl_set_pb_curve(int curve);
void pl_set_pb_ramp(int ramp);
void pl_set_pb_min_volume(int percent);
void pl_set_pb_max_volume(int percent);
void pl_set_pb_auto_mute(bool enabled);
void pl_reset_pb_settings(void);
extern const char *const PRE_NAME[4];
extern const int         PRE_EQ[4][EQ_BANDS];
extern const char *const FQ[EQ_BANDS];
extern const char *const ACCENT_HEX[4];

/* library helpers --------------------------------------------------------- */
int         track_count(void);
int         album_count(void);
const album_t *album_at(int i);              /* i = index among the 6, or NULL */
const album_t *album_by_id(int id);
int         album_track_count(int album);
int         album_track_at(int album, int position);
int         artist_count(void);
const char *artist_at(int i);
int         artist_album_count(int i);
int         artist_album_at(int artist, int position);
int         artist_track_count(int i);
int         artist_track_at(int artist, int position);
int         album_first_track(int album);
int         track_album_index(int id);

/* file tree --------------------------------------------------------------- */
fsnode *fs_root(void);
fsnode *fs_cur(void);                        /* open folder */
void    fs_home(void);
bool    fs_enter(fsnode *dir);
void    fs_up(void);
bool    fs_selected(const fsnode *n);
void    fs_toggle_select(fsnode *n);
void    fs_clear_select(void);
void    fs_delete_selection(void);
int     fs_sel_count(void);
int     fs_playable_in(fsnode *dir, int *ids, int max);
#ifdef SGL_PLAYER_LOCAL_BACKEND
typedef struct {
    int count;
    uint32_t revision;
    bool more;
    bool error;
} local_file_state_t;

local_file_state_t local_file_state(void);
const fsnode *local_file_at(int index);
bool local_file_enter(int index);
void local_file_prefetch(int visible_end);
void local_file_close(void);
int local_music_folder_count(void);
const char *local_music_folder_name(int folder);
int local_music_folder_track_count(int folder);
const fsnode *local_music_folder_track_at(int folder, int index);
#endif

/* tick -------------------------------------------------------------------- */
/* advances playback + sleep timer; returns true when the screen must repaint
 * because of a discrete change (track change, sleep fired). */
bool pl_tick(int dt_ms);

#ifdef __cplusplus
}
#endif

#endif /* MODEL_H */


/*
 * model.c - library / queue / playback / settings / file tree.
 */
#include "model.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const trk_t TR[TR_N] = {
    { 0, "midnight drive",  "neon harbor", "afterglow",  222 },
    { 1, "city lights fade","neon harbor", "afterglow",  198 },
    { 2, "afterglow",       "neon harbor", "afterglow",  245 },
    { 3, "salt air",        "neon harbor", "horizon",    176 },
    { 4, "last ferry",      "neon harbor", "horizon",    211 },
    { 5, "static bloom",    "neon harbor", "static",     192 },
    { 6, "glass rain",      "aoi",         "glass rain", 192 },
    { 7, "slow orbit",      "kite & sea",  "slow orbit", 228 },
    { 8, "low tide",        "kite & sea",  "slow orbit", 261 },
    { 9, "雾中岛屿",         "林夕岚",       "雾中岛屿",   245 },
};

const album_t ALB[ALB_N] = {
    { "afterglow",  "neon harbor", 0, 0 },
    { "horizon",    "neon harbor", 1, 1 },
    { "static",     "neon harbor", 2, 2 },
    { "glass rain", "aoi",         3, 3 },
    { "slow orbit", "kite & sea",  4, 4 },
    { "雾中岛屿",    "林夕岚",      5, 5 },
};

const char *const LY[LY_N] = {
    "雨落在霓虹的边缘", "街灯把影子拉得很长", "风把城市吹成海",
    "我们沿着光慢慢走", "把时间调慢一点点", "让这一刻停在耳边",
    "直到天亮之前", "把名字写进夜里", "夜还很长，别说再见",
    "别回头，也别告别",
};

const char *const PRE_NAME[4] = { "pop", "rock", "jazz", "flat" };
const int PRE_EQ[4][EQ_BANDS] = {
    { 4, 2, 0, 3, 5 },
    { 5, 3, -1, 3, 5 },
    { 3, 2, -2, 2, 4 },
    { 0, 0, 0, 0, 0 },
};
const char *const FQ[EQ_BANDS] = { "60", "230", "910", "3.6k", "14k" };
const char *const ACCENT_HEX[4] = { "#FA6800", "#D80073", "#1BA1E2", "#A4C400" };
static const int ACCENT_RGB[4] = { 0xFA6800, 0xD80073, 0x1BA1E2, 0xA4C400 };

model_t M;

static struct {
    int queue[TR_N];
    int queue_count;
    int queue_index;
    int position_ms;
    bool playing;
} s_playback;

/* ============================================================ file tree === */
#define NODE_MAX 48

static fsnode  s_pool[NODE_MAX];
static int     s_pool_n;
static fsnode  s_root;

static fsnode *node_new(void)
{
    fsnode *n;

    if (s_pool_n >= NODE_MAX) return &s_pool[NODE_MAX - 1];
    n = &s_pool[s_pool_n++];
    memset(n, 0, sizeof(*n));
    n->track = -1;
    return n;
}

static fsnode *add_folder(fsnode *parent, const char *name)
{
    fsnode *n;

    if (parent->nkids >= FS_MAX_CHILD) return parent;
    n = node_new();
    snprintf(n->name, sizeof(n->name), "%s", name);
    n->kind = 1;
    parent->kids[parent->nkids++] = n;
    return n;
}

static fsnode *add_file(fsnode *parent, const char *name, const char *meta, int track)
{
    fsnode *n;

    if (parent->nkids >= FS_MAX_CHILD) return NULL;
    n = node_new();
    snprintf(n->name, sizeof(n->name), "%s", name);
    if (meta != NULL) snprintf(n->meta, sizeof(n->meta), "%s", meta);
    n->kind = 0;
    n->track = track;
    parent->kids[parent->nkids++] = n;
    return n;
}

static fsnode *kid(fsnode *parent, const char *name)
{
    for (int i = 0; i < parent->nkids; i++)
        if (strcmp(parent->kids[i]->name, name) == 0) return parent->kids[i];
    return NULL;
}

static void set_meta(fsnode *n, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(n->meta, sizeof(n->meta), fmt, ap);
    va_end(ap);
}

static void build_tree(void)
{
    fsnode *music, *videos, *pictures, *lyrics, *sys;

    s_pool_n = 0;
    memset(&s_root, 0, sizeof(s_root));
    snprintf(s_root.name, sizeof(s_root.name), "files");

    music    = add_folder(&s_root, "music");
    videos   = add_folder(&s_root, "videos");
    pictures = add_folder(&s_root, "pictures");
    lyrics   = add_folder(&s_root, "lyrics");
    sys      = add_file(&s_root, "system", "hidden", -1);
    sys->kind = 2;

    for (int i = 0; i < TR_N; i++) {
        fsnode *artist, *album;

        if (!M.alive[i]) continue;
        artist = kid(music, TR[i].artist);
        if (artist == NULL) artist = add_folder(music, TR[i].artist);
        album = kid(artist, TR[i].album);
        if (album == NULL) album = add_folder(artist, TR[i].album);

        char name[48], meta[16];
        unsigned duration = TR[i].dur > 0 ? (unsigned)TR[i].dur : 0;
        snprintf(name, sizeof(name), "%02d %s.flac", i + 1, TR[i].title);
        snprintf(meta, sizeof(meta), "%u.%u MB", 20 + duration / 10, duration % 10);
        add_file(album, name, meta, i);
    }
    add_file(videos, "neon-drive.mp4", "86 MB", -1);
    add_file(videos, "city-night.mp4", "142 MB", -1);
    add_file(pictures, "cover-afterglow.jpg", "182 KB", -1);
    add_file(pictures, "tour-01.jpg", "2.4 MB", -1);
    add_file(pictures, "tour-02.jpg", "2.1 MB", -1);
    add_file(lyrics, "midnight-drive.lrc", "3 KB", -1);
    add_file(lyrics, "afterglow.lrc", "3 KB", -1);

    for (int i = 0; i < s_root.nkids; i++) {
        fsnode *n = s_root.kids[i];
        if (n->kind == 1) set_meta(n, "%d items", n->nkids);
    }
    for (int i = 0; i < music->nkids; i++) {
        fsnode *a = music->kids[i];
        set_meta(a, "%d items", a->nkids);
        for (int j = 0; j < a->nkids; j++)
            if (a->kids[j]->kind == 1) set_meta(a->kids[j], "%d songs", a->kids[j]->nkids);
    }
}

/* ============================================================== library === */
static struct {
    const char *albums[8];
    int         album_n;
    const char *artists[8];
    int         artist_n;
    bool        valid;
} s_lib;

static void lib_build(void)
{
    if (s_lib.valid) return;
    s_lib.album_n = 0;
    s_lib.artist_n = 0;
    for (int pass = 0; pass < 2; pass++) {
        const char **list = pass ? s_lib.artists : s_lib.albums;
        int *n = pass ? &s_lib.artist_n : &s_lib.album_n;

        for (int i = 0; i < TR_N; i++) {
            const char *v = pass ? TR[i].artist : TR[i].album;
            bool seen = false;

            if (!M.alive[i]) continue;
            for (int k = 0; k < *n; k++) if (strcmp(list[k], v) == 0) { seen = true; break; }
            if (!seen && *n < 8) list[(*n)++] = v;
        }
    }
    for (int i = 1; i < s_lib.artist_n; i++) {   /* JS .sort(): code-unit order */
        const char *v = s_lib.artists[i];
        int j = i - 1;
        while (j >= 0 && strcmp(s_lib.artists[j], v) > 0) {
            s_lib.artists[j + 1] = s_lib.artists[j];
            j--;
        }
        s_lib.artists[j + 1] = v;
    }
    s_lib.valid = true;
}

static void lib_dirty(void) { s_lib.valid = false; }

int track_count(void) { return TR_N; }
int album_count(void) { lib_build(); return s_lib.album_n; }

const album_t *album_by_id(int id)
{
    return id >= 0 && id < ALB_N ? &ALB[id] : NULL;
}

const album_t *album_at(int i)
{
    lib_build();
    if (i < 0 || i >= s_lib.album_n) return NULL;
    for (int k = 0; k < ALB_N; k++)
        if (strcmp(ALB[k].name, s_lib.albums[i]) == 0) return &ALB[k];
    return NULL;
}

int album_track_count(int album)
{
    int n = 0;

    for (int i = 0; i < TR_N; i++)
        if (M.alive[i] && strcmp(TR[i].album, ALB[album].name) == 0) n++;
    return n;
}

int album_track_at(int album, int position)
{
    const album_t *entry = album_by_id(album);
    if (entry == NULL || position < 0) return -1;
    for (int i = 0; i < TR_N; i++)
        if (M.alive[i] && strcmp(TR[i].album, entry->name) == 0 && position-- == 0)
            return i;
    return -1;
}

int artist_count(void) { lib_build(); return s_lib.artist_n; }

const char *artist_at(int i)
{
    lib_build();
    return (i >= 0 && i < s_lib.artist_n) ? s_lib.artists[i] : "";
}

int artist_album_count(int i)
{
    const char *a = artist_at(i);
    const char *seen[8];
    int n = 0;

    for (int k = 0; k < TR_N; k++) {
        bool dup = false;

        if (!M.alive[k] || strcmp(TR[k].artist, a) != 0) continue;
        for (int j = 0; j < n; j++) if (strcmp(seen[j], TR[k].album) == 0) dup = true;
        if (!dup && n < 8) seen[n++] = TR[k].album;
    }
    return n;
}

int artist_album_at(int artist, int position)
{
    const char *name = artist_at(artist);
    bool seen[ALB_N] = {false};
    for (int i = 0; i < TR_N; i++) {
        if (!M.alive[i] || strcmp(TR[i].artist, name) != 0) continue;
        int album = track_album_index(i);
        if (!seen[album] && position-- == 0) return album;
        seen[album] = true;
    }
    return -1;
}

int artist_track_count(int i)
{
    const char *a = artist_at(i);
    int n = 0;

    for (int k = 0; k < TR_N; k++) if (M.alive[k] && strcmp(TR[k].artist, a) == 0) n++;
    return n;
}

int artist_track_at(int artist, int position)
{
    const char *name = artist_at(artist);
    for (int i = 0; i < TR_N; i++)
        if (M.alive[i] && strcmp(TR[i].artist, name) == 0 && position-- == 0)
            return i;
    return -1;
}

int album_first_track(int album)
{
    for (int i = 0; i < TR_N; i++)
        if (M.alive[i] && strcmp(TR[i].album, ALB[album].name) == 0) return i;
    return 0;
}

int track_album_index(int id)
{
    if (id < 0 || id >= TR_N) return 0;
    for (int k = 0; k < ALB_N; k++)
        if (strcmp(ALB[k].name, TR[id].album) == 0) return k;
    return 0;
}

/* ============================================================= playback === */
const trk_t *trk(int id) { return (id >= 0 && id < TR_N) ? &TR[id] : &TR[0]; }
bool trk_alive(int id) { return id >= 0 && id < TR_N && M.alive[id]; }

const trk_t *cur_trk(void)
{
    int id = (s_playback.queue_count > 0) ? s_playback.queue[s_playback.queue_index] : 0;

    if (id < 0 || id >= TR_N) id = 0;
    return &TR[id];
}

bool pl_is_current_track(int id) { return cur_trk()->id == id; }

int pl_position_ms(void) { return s_playback.position_ms; }
int pl_duration_ms(void) { return cur_trk()->dur * 1000; }
bool pl_is_playing(void) { return s_playback.playing; }

void pl_debug_set_state(int position_ms, bool playing)
{
    s_playback.position_ms = position_ms;
    s_playback.playing = playing;
}

int pl_lyric_count(void) { return LY_N; }

int pl_lyric_index(void)
{
    int d = cur_trk()->dur;
    int i = d > 0 ? (int)((int64_t)s_playback.position_ms * LY_N / ((int64_t)d * 1000)) : 0;

    if (i < 0) i = 0;
    if (i > LY_N - 1) i = LY_N - 1;
    return i;
}

const char *pl_lyric_line(int index)
{
    return index >= 0 && index < LY_N ? LY[index] : NULL;
}

const char *pl_lyric_trans(int index)
{
    (void)index;
    return NULL;
}

bool pl_lyric_timing(int index, int *start_ms, int *end_ms)
{
    int d = cur_trk()->dur * 1000;
    if (index < 0 || index >= LY_N || d <= 0) return false;
    if (start_ms) *start_ms = (int)((int64_t)index * d / LY_N);
    if (end_ms) *end_ms = (int)((int64_t)(index + 1) * d / LY_N);
    return true;
}

static void play_queue(int id, const int *list, int n)
{
    int order[TR_N], m = 0;

    if (!trk_alive(id)) return;
    for (int i = 0; i < n && m < TR_N; i++)
        if (trk_alive(list[i])) order[m++] = list[i];
    if (m == 0) order[m++] = id;

    if (M.shuffle) {
        int rest[TR_N], r = 0;

        for (int i = 0; i < m; i++) if (order[i] != id) rest[r++] = order[i];
        for (int i = r - 1; i > 0; i--) {
            int j = rand() % (i + 1), t = rest[i];
            rest[i] = rest[j];
            rest[j] = t;
        }
        s_playback.queue_count = 0;
        s_playback.queue[s_playback.queue_count++] = id;
        for (int i = 0; i < r; i++) s_playback.queue[s_playback.queue_count++] = rest[i];
        s_playback.queue_index = 0;
    } else {
        memcpy(s_playback.queue, order, sizeof(int) * (size_t)m);
        s_playback.queue_count = m;
        s_playback.queue_index = 0;
        for (int i = 0; i < m; i++) {
            if (s_playback.queue[i] == id) {
                s_playback.queue_index = i;
                break;
            }
        }
    }
    s_playback.position_ms = 0;
    s_playback.playing = true;
}

void pl_play_track(int id, pl_track_scope_t scope, int group)
{
    (void)group;
    if (!trk_alive(id)) return;
    if (scope == PL_TRACKS_FOLDER) {
        int ids[FS_MAX_CHILD];
        int count = fs_playable_in(fs_cur(), ids, FS_MAX_CHILD);
        play_queue(id, ids, count);
        return;
    }

    const trk_t *selected = trk(id);
    int ids[TR_N], count = 0;
    for (int i = 0; i < TR_N; i++) {
        if (!trk_alive(i)) continue;
        if (scope == PL_TRACKS_ALBUM && strcmp(TR[i].album, selected->album) != 0) continue;
        if (scope == PL_TRACKS_ARTIST && strcmp(TR[i].artist, selected->artist) != 0) continue;
        ids[count++] = i;
    }
    play_queue(id, ids, count);
}

void pl_play_album(int album)
{
    int ids[TR_N], n = 0;

    for (int i = 0; i < TR_N; i++)
        if (M.alive[i] && strcmp(TR[i].album, ALB[album].name) == 0) ids[n++] = i;
    if (n > 0) play_queue(ids[0], ids, n);
}

void pl_play_folder(void)
{
    int ids[FS_MAX_CHILD];
    int n = fs_playable_in(fs_cur(), ids, FS_MAX_CHILD);
    if (n > 0) play_queue(ids[0], ids, n);
}

void pl_play_selection(void)
{
    int ids[FS_MAX_CHILD], n = 0;

    for (int i = 0; i < M.nsel; i++)
        if (M.sel[i]->track >= 0) ids[n++] = M.sel[i]->track;
    if (n > 0) play_queue(ids[0], ids, n);
}

void pl_toggle(void) { s_playback.playing = !s_playback.playing; }

void pl_next(int dir)
{
    if (s_playback.queue_count == 0) return;
    s_playback.queue_index = (s_playback.queue_index + dir + s_playback.queue_count) % s_playback.queue_count;
    s_playback.position_ms = 0;
}

void pl_prev_or_restart(void)
{
    if (s_playback.position_ms > 3000) s_playback.position_ms = 0;
    else pl_next(-1);
}

void pl_seek_ms(int ms)
{
    if (ms < 0) ms = 0;
    if (ms > pl_duration_ms()) ms = pl_duration_ms();
    s_playback.position_ms = ms;
}

void pl_set_volume(int v)
{
    if (v < 0) v = 0;
    if (v > VOL_MAX) v = VOL_MAX;
    M.volume = v;
}

void pl_set_accent(int idx)
{
    if (idx < 0) idx = 0;
    if (idx >= 4) idx = 3;
    M.accent = idx;
}

void pl_set_shuffle(bool shuffle) { M.shuffle = shuffle; }

int pl_accent_rgb(int idx)
{
    if (idx < 0 || idx >= 4) idx = 0;
    return ACCENT_RGB[idx];
}

void pl_cycle_sleep(void)
{
    static const int steps[4] = { 0, 15, 30, 60 };
    int k = 0;

    for (int i = 0; i < 4; i++) if (steps[i] == M.sleep_min) k = i;
    M.sleep_min = steps[(k + 1) % 4];
    M.sleep_left_s = M.sleep_min * 60;
}

void pl_cycle_sleep_label(char *out, int n)
{
    if (M.sleep_min == 0) snprintf(out, (size_t)n, "off");
    else snprintf(out, (size_t)n, "%d minutes", M.sleep_min);
}

void pl_set_brightness(int pct)
{
    if (pct < 30) pct = 30;
    if (pct > 100) pct = 100;
    M.brightness = pct;
}

void pl_set_eq(int band, int val)
{
    if (band < 0 || band >= EQ_BANDS) return;
    if (val < -6) val = -6;
    if (val > 6) val = 6;
    M.eq[band] = val;
    M.preset = -1;
}

void pl_apply_preset(int preset)
{
    if (preset < 0 || preset >= 4) return;
    for (int i = 0; i < EQ_BANDS; i++) M.eq[i] = PRE_EQ[preset][i];
    M.preset = preset;
}

const char *pl_preset_name(int preset)
{
    return (preset >= 0 && preset < 4) ? PRE_NAME[preset] : "custom";
}

/* ============================================================ file tree === */
fsnode *fs_root(void) { return &s_root; }
fsnode *fs_cur(void) { return M.path_n > 0 ? M.path[M.path_n - 1] : &s_root; }
void fs_home(void) { M.path_n = 0; fs_clear_select(); }

bool fs_enter(fsnode *dir)
{
    if (dir == NULL || dir->kind != 1) return false;
    if (M.path_n >= PL_PATH_MAX) return false;
    M.path[M.path_n++] = dir;
    fs_clear_select();
    return true;
}

void fs_up(void)
{
    if (M.path_n > 0) M.path_n--;
    fs_clear_select();
}

bool fs_selected(const fsnode *n)
{
    for (int i = 0; i < M.nsel; i++) if (M.sel[i] == n) return true;
    return false;
}

void fs_toggle_select(fsnode *n)
{
    for (int i = 0; i < M.nsel; i++) {
        if (M.sel[i] == n) {
            for (int j = i; j < M.nsel - 1; j++) M.sel[j] = M.sel[j + 1];
            M.nsel--;
            if (M.nsel == 0) M.sel_mode = false;
            return;
        }
    }
    if (M.nsel < FS_MAX_CHILD) {
        M.sel[M.nsel++] = n;
        M.sel_mode = true;
    }
}

void fs_clear_select(void)
{
    M.nsel = 0;
    M.sel_mode = false;
}

int fs_sel_count(void) { return M.nsel; }

int fs_playable_in(fsnode *dir, int *ids, int max)
{
    int n = 0;

    for (int i = 0; i < dir->nkids && n < max; i++)
        if (dir->kids[i]->kind == 0 && dir->kids[i]->track >= 0) ids[n++] = dir->kids[i]->track;
    return n;
}

static void kill_node(fsnode *n)
{
    if (n == NULL) return;
    if (n->track >= 0) M.alive[n->track] = false;
    for (int i = 0; i < n->nkids; i++) kill_node(n->kids[i]);
}

/* rebuild tree + queue after tracks disappear, then reopen the same folder */
static void after_delete(void)
{
    char names[PL_PATH_MAX][40];
    int depth = M.path_n;
    int ids[TR_N], n = 0;
    fsnode *p;
    int cur;

    for (int i = 0; i < depth; i++) snprintf(names[i], sizeof(names[i]), "%s", M.path[i]->name);
    cur = (s_playback.queue_count > 0) ? s_playback.queue[s_playback.queue_index] : 0;

    lib_dirty();
    build_tree();

    for (int i = 0; i < s_playback.queue_count; i++) {
        int id = s_playback.queue[i];
        if (trk_alive(id)) ids[n++] = id;
    }
    if (n == 0) for (int i = 0; i < TR_N; i++) if (M.alive[i]) ids[n++] = i;
    s_playback.queue_count = n;
    s_playback.queue_index = 0;
    for (int i = 0; i < n; i++) if (ids[i] == cur) { s_playback.queue_index = i; break; }
    memcpy(s_playback.queue, ids, sizeof(int) * (size_t)n);
    if (n > 0 && !trk_alive(cur)) s_playback.position_ms = 0;

    M.path_n = 0;
    p = &s_root;
    for (int d = 0; d < depth; d++) {
        fsnode *next = kid(p, names[d]);
        if (next == NULL) break;
        M.path[M.path_n++] = next;
        p = next;
    }
}

void fs_delete_selection(void)
{
    fsnode *dir = fs_cur();

    for (int s = 0; s < M.nsel; s++) {
        fsnode *n = M.sel[s];
        for (int i = 0; i < dir->nkids; i++) {
            if (dir->kids[i] != n) continue;
            kill_node(n);
            for (int j = i; j < dir->nkids - 1; j++) dir->kids[j] = dir->kids[j + 1];
            dir->nkids--;
            break;
        }
    }
    M.nsel = 0;
    M.sel_mode = false;
    after_delete();
}

static void clamp_pb_limits(void)
{
    int mx = ((M.pb.max_volume + 2) / 5) * 5;
    if (mx < PB_VOL_MAX_MIN_PCT) mx = PB_VOL_MAX_MIN_PCT;
    if (mx > 100) mx = 100;
    int mn = ((M.pb.min_volume + 2) / 5) * 5;
    if (mn < 0) mn = 0;
    if (mn > PB_VOL_MIN_MAX_PCT) mn = PB_VOL_MIN_MAX_PCT;
    if (mn + PB_VOL_SPAN_MIN_PCT > mx) mn = mx - PB_VOL_SPAN_MIN_PCT;
    if (mn < 0) mn = 0;
    M.pb.min_volume = (uint8_t)mn;
    M.pb.max_volume = (uint8_t)mx;
}

void pl_reset_pb_settings(void)
{
    M.pb.output_level = PB_GAIN_0V5;
    M.pb.amp_class = PB_AMP_CLASS_H;
    M.pb.dac_filter = PB_FILTER_FAST_LL;
    M.pb.high_pass = 1;
    M.pb.balance_half_db = 0;
    M.pb.volume_curve = PB_CURVE_STANDARD;
    M.pb.volume_ramp = PB_RAMP_SOFT;
    M.pb.min_volume = 0;
    M.pb.max_volume = 100;
    M.pb.auto_mute = 1;
}

void pl_set_pb_gain(int level)
{
    if (level >= 0 && level < PB_GAIN_COUNT) M.pb.output_level = (uint8_t)level;
}

void pl_set_pb_amp(int amp_class)
{
    if (amp_class >= 0 && amp_class < PB_AMP_COUNT) M.pb.amp_class = (uint8_t)amp_class;
}

void pl_set_pb_filter(int filter)
{
    if (filter >= 0 && filter < PB_FILTER_COUNT) M.pb.dac_filter = (uint8_t)filter;
}

void pl_set_pb_high_pass(bool enabled) { M.pb.high_pass = enabled ? 1 : 0; }

void pl_set_pb_balance(int half_db)
{
    if (half_db < -PB_BALANCE_MAX_HALF_DB) half_db = -PB_BALANCE_MAX_HALF_DB;
    if (half_db > PB_BALANCE_MAX_HALF_DB) half_db = PB_BALANCE_MAX_HALF_DB;
    M.pb.balance_half_db = (int8_t)half_db;
}

void pl_set_pb_curve(int curve)
{
    if (curve >= 0 && curve < PB_CURVE_COUNT) M.pb.volume_curve = (uint8_t)curve;
}

void pl_set_pb_ramp(int ramp)
{
    if (ramp >= 0 && ramp < PB_RAMP_COUNT) M.pb.volume_ramp = (uint8_t)ramp;
}

void pl_set_pb_min_volume(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > PB_VOL_MIN_MAX_PCT) percent = PB_VOL_MIN_MAX_PCT;
    M.pb.min_volume = (uint8_t)percent;
    clamp_pb_limits();
}

void pl_set_pb_max_volume(int percent)
{
    if (percent < PB_VOL_MAX_MIN_PCT) percent = PB_VOL_MAX_MIN_PCT;
    if (percent > 100) percent = 100;
    M.pb.max_volume = (uint8_t)percent;
    clamp_pb_limits();
}

void pl_set_pb_auto_mute(bool enabled) { M.pb.auto_mute = enabled ? 1 : 0; }

/* ================================================================ init === */
void model_init(void)
{
    memset(&M, 0, sizeof(M));
    pl_reset_pb_settings();
    for (int i = 0; i < TR_N; i++) M.alive[i] = true;
    s_playback.queue_count = TR_N;
    for (int i = 0; i < TR_N; i++) s_playback.queue[i] = i;
    s_playback.queue_index = 0;
    s_playback.playing = false;
    s_playback.position_ms = 0;
    M.volume = 12;
    M.shuffle = false;
    M.sleep_min = 0;
    M.sleep_left_s = 0;
    M.brightness = 100;
    M.accent = 0;
    for (int i = 0; i < EQ_BANDS; i++) M.eq[i] = PRE_EQ[0][i];
    M.preset = 0;
    M.tone = true;
    M.tab = 0;
    M.path_n = 0;
    M.nsel = 0;
    M.sel_mode = false;
    srand(1234);
    build_tree();
    lib_dirty();
    lib_build();
}

/* ================================================================= tick === */
static int s_sleep_acc;

bool pl_tick(int dt_ms)
{
    bool changed = false;

    if (s_playback.playing) {
        s_playback.position_ms += dt_ms;
        while (pl_duration_ms() > 0 && s_playback.position_ms >= pl_duration_ms()) {
            s_playback.position_ms -= pl_duration_ms();
            changed = true;
            if (M.repeat == 2) continue;
            if (!M.repeat && s_playback.queue_index + 1 >= s_playback.queue_count) {
                s_playback.position_ms = 0;
                s_playback.playing = false;
                break;
            }
            pl_next(1);
        }
    }
    if (M.sleep_min > 0) {
        s_sleep_acc += dt_ms;
        while (s_sleep_acc >= 1000) {
            s_sleep_acc -= 1000;
            if (--M.sleep_left_s <= 0) {
                M.sleep_min = 0;
                M.sleep_left_s = 0;
                s_playback.playing = false;
                s_sleep_acc = 0;
                changed = true;
                break;
            }
        }
    } else {
        s_sleep_acc = 0;
    }
    return changed;
}


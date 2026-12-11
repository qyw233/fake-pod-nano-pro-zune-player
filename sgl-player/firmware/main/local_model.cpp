#include "model.h"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <strings.h>

#include "bluetooth_audio.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "local_media.h"
#include "local_player.h"
#include "music_index.h"
#include "usb_mode.h"
#include "media_catalog_v2.h"
#include "media_groups_v2.h"

model_t M;
const char *const PRE_NAME[4] = {"pop", "rock", "jazz", "flat"};
const char *const FQ[EQ_BANDS] = {"60", "230", "910", "3.6k", "14k"};

namespace {
constexpr uint32_t kNoTrack = UINT32_MAX;
constexpr char kMount[] = "/sdcard";
constexpr trk_t kEmpty = {-1, "No track", "", "", 0};
constexpr int kAccent[] = {0xFA6800, 0xD80073, 0x1BA1E2, 0xA4C400};

struct Queue {
    const uint32_t *tracks;
    int count;
    int position;
    pl_track_scope_t scope = PL_TRACKS_ALL;
    int group = -1;

    uint32_t at(int index) const { return tracks ? tracks[index] : static_cast<uint32_t>(index); }
    int find(uint32_t track) const {
        for (int i = 0; i < count; ++i) if (at(i) == track) return i;
        return -1;
    }
};

struct ArtistAlbums {
    static constexpr int kMax = 128;
    int artist = -1;
    int count = 0;
    int indices[kMax] = {};
};

struct Folder {
    int first;
    int count;
};

Queue queue;
ArtistAlbums artist_albums;
AudioStateSnapshot audio;
local_settings_t settings;
uint32_t selection = kNoTrack;
uint32_t handled_end_revision;
bool play_pending;
int64_t play_requested_ms;
int64_t volume_requested_ms;
uint32_t play_started_revision;
uint32_t retained_position_ms;
struct {
    uint32_t token;
    uint32_t playback_revision;
    uint32_t position;
} pending_seek;
uint32_t next_seek_token;
uint32_t checkpoint_track = kNoTrack;
uint32_t checkpoint_position_ms;
pl_track_scope_t checkpoint_scope = PL_TRACKS_ALL;
int checkpoint_group = -1;
bool playback_detached = true;
bool bluetooth_resume;
int bluetooth_role = BT_AUDIO_OFF;
uint32_t *filtered_tracks;
uint32_t *folder_track_ids;
Folder *music_folders;
int music_folder_count;
int songs;
bool catalog_checked;
int last_battery = -1;
int64_t sleep_deadline_ms;
int64_t paused_since_ms;
fsnode directory;
LocalDirectoryPage *files;
LocalDirectoryPage *file_tail;
LocalDirectoryPage *file_cursor;
char path[LOCAL_PATH_LENGTH] = "/sdcard";
local_file_state_t file_state;
bool file_opened;
bool file_loading;
int64_t file_retry_ms;

bool supported(MediaFormat format)
{
    return format == MediaFormat::MP3 || format == MediaFormat::FLAC ||
           format == MediaFormat::WAV || format == MediaFormat::OPUS || format == MediaFormat::APE;
}

const char *present(const char *value, const char *fallback = "")
{
    return value && *value ? value : fallback;
}

int64_t millis() { return esp_timer_get_time() / 1000; }

void short_name(char *out, size_t capacity, const char *name)
{
    size_t length = std::min(strlen(name), capacity - 1);
    while (length > 0 && (static_cast<unsigned char>(name[length]) & 0xC0) == 0x80) --length;
    memcpy(out, name, length);
    out[length] = '\0';
}

bool start_track(Queue next, int position, uint32_t start_ms = 0)
{
    if (position < 0 || position >= next.count) return false;
    const uint32_t id = next.at(position);
    if (!trk_alive(id) || !local_submit_audio(LocalAudioCommand::Play, id, start_ms)) return false;
    queue = next;
    queue.position = position;
    selection = id;
    pending_seek = {};
    retained_position_ms = start_ms;
    playback_detached = true;
    bluetooth_resume = false;
    play_pending = true;
    play_requested_ms = millis();
    play_started_revision = audio.playback_revision;
    return true;
}

bool try_step(int dir)
{
    if (queue.count <= 0) return false;
    int position = queue.position;
    if (selection == kNoTrack) {
        position = dir > 0 ? 0 : queue.count - 1;
    } else if (dir > 0 && M.shuffle && queue.count > 1) {
        position = (position + 1 + esp_random() % (queue.count - 1)) % queue.count;
    } else {
        position = (position + dir + queue.count) % queue.count;
    }
    for (int i = 0; i < queue.count; ++i) {
        if (trk_alive(queue.at(position))) return start_track(queue, position);
        position = (position + dir + queue.count) % queue.count;
    }
    return false;
}

void restore_bookmark();

bool update_catalog()
{
    if (catalog_checked || local_library_scanning()) return false;
    catalog_checked = true;
    const MusicCatalogV2 *catalog = media_catalog_v2_current();
    if (!catalog) return true;
    songs = catalog->track_count;
    const auto *tracks = catalog->tracks;
    const auto *end = tracks ? tracks + songs : tracks;
    const auto *unsupported = tracks ? std::find_if(tracks, end, [](const TrackRowV2 &row) {
        return !supported(row.format);
    }) : end;
    if (unsupported != end) {
        filtered_tracks = static_cast<uint32_t *>(heap_caps_malloc(songs * sizeof(uint32_t),
                                                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (filtered_tracks) {
            songs = 0;
            for (uint32_t i = 0; i < catalog->track_count; ++i) {
                if (supported(tracks[i].format)) filtered_tracks[songs++] = i;
            }
        }
    }
    queue = {filtered_tracks, songs, 0};
    restore_bookmark();
    return true;
}

bool matches_track()
{
    return selection != kNoTrack && audio.track_index == selection && audio.source == AudioPlaybackSource::Local;
}

Queue album_queue(int album)
{
    MediaAlbumGroupViewV2 view;
    return album >= 0 && media_groups_v2_get_album(album, &view)
        ? Queue{view.track_indices, static_cast<int>(view.track_count), 0, PL_TRACKS_ALBUM, album} : Queue{};
}

Queue artist_queue(int artist)
{
    MediaArtistGroupViewV2 view;
    return artist >= 0 && media_groups_v2_get_artist(artist, &view)
        ? Queue{view.track_indices, static_cast<int>(view.track_count), 0, PL_TRACKS_ARTIST, artist} : Queue{};
}

struct FolderPath {
    const char *text;
    size_t length;
};

FolderPath folder_path(const MusicCatalogV2 *catalog, uint32_t id)
{
    const char *path = media_catalog_v2_pool_str(catalog, catalog->tracks[id].path_off);
    const char *end = path ? strrchr(path, '/') : nullptr;
    return end ? FolderPath{path, static_cast<size_t>(end - path)} : FolderPath{"", 0};
}

int compare_folders(FolderPath left, FolderPath right)
{
    const int order = strncasecmp(left.text, right.text, std::min(left.length, right.length));
    if (order) return order;
    return (left.length > right.length) - (left.length < right.length);
}

void build_music_folders()
{
    if (folder_track_ids || !catalog_checked || songs <= 0) return;
    const auto *catalog = media_catalog_v2_current();
    if (!catalog) return;
    const auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    auto *ids = static_cast<uint32_t *>(heap_caps_malloc(songs * sizeof(uint32_t), caps));
    auto *folders = static_cast<Folder *>(heap_caps_malloc(songs * sizeof(Folder), caps));
    if (!ids || !folders) {
        heap_caps_free(ids);
        heap_caps_free(folders);
        return;
    }

    int count = 0;
    for (int i = 0; i < songs; ++i) {
        const uint32_t id = local_track_at(i);
        if (supported(catalog->tracks[id].format) && folder_path(catalog, id).length) ids[count++] = id;
    }
    std::sort(ids, ids + count, [catalog](uint32_t left, uint32_t right) {
        const int order = compare_folders(folder_path(catalog, left), folder_path(catalog, right));
        return order < 0 || (order == 0 && left < right);
    });
    FolderPath current = {"", 0};
    for (int i = 0; i < count; ++i) {
        const FolderPath next = folder_path(catalog, ids[i]);
        if (compare_folders(current, next) != 0) {
            folders[music_folder_count++] = {i, 0};
            current = next;
        }
        ++folders[music_folder_count - 1].count;
    }
    folder_track_ids = ids;
    music_folders = folders;
}

int folder_for_track(uint32_t track)
{
    const auto *catalog = media_catalog_v2_current();
    if (!catalog || track >= catalog->track_count) return -1;
    build_music_folders();
    const FolderPath path = folder_path(catalog, track);
    int low = 0, high = music_folder_count;
    while (low < high) {
        const int middle = low + (high - low) / 2;
        const int order = compare_folders(path, folder_path(catalog, folder_track_ids[music_folders[middle].first]));
        if (order == 0) return middle;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return -1;
}

Queue folder_queue(int folder)
{
    build_music_folders();
    if (folder < 0 || folder >= music_folder_count) return {};
    const Folder entry = music_folders[folder];
    return {folder_track_ids + entry.first, entry.count, 0, PL_TRACKS_FOLDER, folder};
}

uint64_t artist_key(const char *name)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (; name && *name; ++name) {
        hash = (hash ^ static_cast<uint8_t>(*name)) * UINT64_C(1099511628211);
    }
    return hash;
}

int album_for_track(uint32_t id)
{
    const auto *catalog = media_catalog_v2_current();
    if (!catalog || id >= catalog->track_count) return -1;
    const uint32_t album = catalog->tracks[id].album_id;
    for (uint32_t i = 0; i < catalog->album_group_count; ++i) {
        if (catalog->album_groups[i].entity_id == album) return i;
    }
    return -1;
}

int artist_for_track(uint32_t id, uint64_t saved_key = 0)
{
    const auto *catalog = media_catalog_v2_current();
    if (!catalog || id >= catalog->track_count) return -1;
    const auto &track = catalog->tracks[id];
    int primary = -1;
    for (unsigned ref = 0; ref < track.artist_ref_count; ++ref) {
        const uint32_t artist = catalog->track_artist_refs[track.artist_ref_start + ref].artist_id;
        for (uint32_t i = 0; i < catalog->artist_group_count; ++i) {
            if (catalog->artist_groups[i].entity_id != artist) continue;
            if (primary < 0) primary = i;
            if (!saved_key || artist_key(artist_at(i)) == saved_key) return i;
            break;
        }
    }
    return primary;
}

Queue queue_for_scope(uint32_t track, pl_track_scope_t scope, int group)
{
    switch (scope) {
    case PL_TRACKS_ALBUM: return album_queue(group >= 0 ? group : album_for_track(track));
    case PL_TRACKS_ARTIST: return artist_queue(group >= 0 ? group : artist_for_track(track));
    case PL_TRACKS_FOLDER: return folder_queue(group >= 0 ? group : folder_for_track(track));
    case PL_TRACKS_ALL: return {filtered_tracks, songs, 0};
    }
    return {};
}

void restore_bookmark()
{
    const auto &saved = local_bookmark_load();
    if (!saved.path[0]) return;
    for (int i = 0; i < songs; ++i) {
        const int id = local_track_at(i);
        MediaTrackViewV2 track;
        if (!media_catalog_v2_get_track_view(id, &track) || !track.path ||
            strcasecmp(saved.path, track.path) != 0) continue;
        const auto scope = saved.scope <= PL_TRACKS_FOLDER
            ? static_cast<pl_track_scope_t>(saved.scope) : PL_TRACKS_ALL;
        const int group = scope == PL_TRACKS_ARTIST ? artist_for_track(id, saved.artist_key) : -1;
        Queue restored = queue_for_scope(id, scope, group);
        const int position = restored.find(id);
        if (position >= 0) {
            queue = restored;
            queue.position = position;
        } else {
            queue.position = i;
        }
        selection = checkpoint_track = id;
        retained_position_ms = saved.position_ms;
        const uint32_t duration = track.row->technical.duration_ms;
        if (duration && retained_position_ms >= duration) retained_position_ms = 0;
        checkpoint_position_ms = retained_position_ms;
        checkpoint_scope = queue.scope;
        checkpoint_group = queue.group;
        return;
    }
}

bool active_audio(AudioPlaybackState state)
{
    return state == AudioPlaybackState::Playing || state == AudioPlaybackState::Paused;
}

void checkpoint(bool force = false)
{
    if (selection == kNoTrack) return;
    constexpr uint32_t interval_ms = 20000;
    if (checkpoint_track == selection && checkpoint_scope == queue.scope && checkpoint_group == queue.group) {
        if (checkpoint_position_ms == retained_position_ms) return;
        if (!force && retained_position_ms >= checkpoint_position_ms &&
            retained_position_ms - checkpoint_position_ms < interval_ms) return;
    }
    checkpoint_track = selection;
    checkpoint_position_ms = retained_position_ms;
    checkpoint_scope = queue.scope;
    checkpoint_group = queue.group;
    const uint64_t key = queue.scope == PL_TRACKS_ARTIST ? artist_key(artist_at(queue.group)) : 0;
    local_bookmark_save(selection, retained_position_ms, queue.scope, key);
}

void cache_artist(int artist)
{
    if (artist_albums.artist == artist) return;
    artist_albums = {artist, 0, {}};
    const auto *catalog = media_catalog_v2_current();
    if (!catalog) return;
    const Queue tracks = artist_queue(artist);
    for (int p = 0; p < tracks.count && artist_albums.count < ArtistAlbums::kMax; ++p) {
        const uint32_t id = catalog->tracks[tracks.at(p)].album_id;
        if (id >= catalog->album_count) continue;
        for (uint32_t group = 0; group < catalog->album_group_count; ++group) {
            if (catalog->album_groups[group].entity_id != id) continue;
            const int index = static_cast<int>(group);
            auto *end = artist_albums.indices + artist_albums.count;
            if (std::find(artist_albums.indices, end, index) == end) {
                artist_albums.indices[artist_albums.count++] = index;
            }
            break;
        }
    }
}

void clear_file_rows()
{
    while (files) {
        auto *page = files;
        files = page->next;
        heap_caps_free(page);
    }
    file_tail = file_cursor = nullptr;
    file_state = {0, file_state.revision + 1, false, false};
    file_loading = false;
    file_retry_ms = 0;
}

void request_directory(const char *name)
{
    short_name(directory.name, sizeof(directory.name), name);
    clear_file_rows();
    file_opened = true;
    file_state.more = true;
    local_file_prefetch(0);
}

LocalFileRow *file_row(int index)
{
    if (index < 0 || index >= file_state.count) return nullptr;
    while (index < file_cursor->first) file_cursor = file_cursor->previous;
    while (index >= file_cursor->first + file_cursor->count) file_cursor = file_cursor->next;
    return &file_cursor->rows[index - file_cursor->first];
}

int track_for_filename(const char *name)
{
    char full_path[LOCAL_PATH_LENGTH];
    const int length = snprintf(full_path, sizeof(full_path), "%s/%s", path, name);
    if (length < 0 || static_cast<size_t>(length) >= sizeof(full_path)) return -1;
    const auto *catalog = media_catalog_v2_current();
    int low = 0;
    int high = catalog ? catalog->track_count : 0;
    while (low < high) {
        const int middle = low + (high - low) / 2;
        MediaTrackViewV2 view;
        if (!media_catalog_v2_get_track_view(middle, &view)) break;
        const int match = strcasecmp(full_path, view.path);
        if (match == 0) return supported(view.row->format) ? middle : -1;
        if (match < 0) high = middle;
        else low = middle + 1;
    }
    return -1;
}

bool update_files()
{
    LocalDirectoryResult result;
    if (!local_media_take_directory(&result)) return false;
    const bool current = file_opened && result.request == file_state.revision;
    auto *page = result.page;
    if (!current) {
        heap_caps_free(page);
        return false;
    }
    file_loading = false;
    file_state.more = result.more;
    file_state.error = result.error;
    if (page && page->count > 0) {
        page->first = file_state.count;
        page->previous = file_tail;
        page->next = nullptr;
        if (file_tail) file_tail->next = page;
        else files = file_cursor = page;
        file_tail = page;
        file_state.count += page->count;
    } else {
        heap_caps_free(page);
        if (result.more) file_retry_ms = millis() + 150;
    }
    return true;
}
} // namespace

void model_init()
{
    settings = local_settings_load();
    M = {};
    M.pb = local_playback_settings_load();
    bt_audio_volume(cs43131_playback_effective_percent(settings.volume));
    M.volume = (settings.volume + 2) / 5;
    M.brightness = settings.brightness;
    M.accent = settings.accent;
    M.shuffle = settings.shuffle;
    volume_requested_ms = millis();
    if (usb_mode_current() == USB_LOCAL) local_media_start();
}

int track_count() { return songs; }
int local_track_at(int position)
{
    if (position < 0 || position >= songs) return -1;
    return filtered_tracks ? static_cast<int>(filtered_tracks[position]) : position;
}

bool trk_alive(int id)
{
    if (id < 0 || local_library_scanning()) return false;
    const auto *catalog = media_catalog_v2_current();
    return catalog && static_cast<uint32_t>(id) < catalog->track_count && supported(catalog->tracks[id].format);
}

const trk_t *trk(int id)
{
    static trk_t entry;
    MediaTrackViewV2 view;
    if (id < 0 || local_library_scanning() || !media_catalog_v2_get_track_view(id, &view)) return &kEmpty;
    entry = {id, present(view.title, "Untitled"), present(view.artist), present(view.album),
             static_cast<int>(view.row->technical.duration_ms / 1000)};
    return &entry;
}

const trk_t *cur_trk()
{
    static trk_t current;
    current = selection == kNoTrack ? kEmpty : *trk(selection);
    return &current;
}

bool pl_is_current_track(int id) { return id >= 0 && selection == static_cast<uint32_t>(id); }
int album_count() { return catalog_checked ? media_groups_v2_album_count() : 0; }
int artist_count() { return catalog_checked ? media_groups_v2_artist_count() : 0; }

const album_t *album_by_id(int id)
{
    static album_t entry;
    MediaAlbumGroupViewV2 view;
    if (!catalog_checked || id < 0 || !media_groups_v2_get_album(id, &view)) return nullptr;
    entry = {present(view.title, "Unknown album"), present(view.artist), -1, id};
    return &entry;
}

const album_t *album_at(int i) { return album_by_id(i); }
int album_track_count(int album) { return album_queue(album).count; }
int album_track_at(int album, int position)
{
    const Queue list = album_queue(album);
    const int id = position >= 0 && position < list.count ? list.at(position) : -1;
    return trk_alive(id) ? id : -1;
}
int album_first_track(int album)
{
    const Queue list = album_queue(album);
    for (int i = 0; i < list.count; ++i) if (trk_alive(list.at(i))) return list.at(i);
    return -1;
}
int track_album_index(int id) { return album_for_track(id); }

const char *artist_at(int i)
{
    MediaArtistGroupViewV2 view;
    return catalog_checked && i >= 0 && media_groups_v2_get_artist(i, &view) ? present(view.name, "Artist") : "Artist";
}
int artist_album_count(int i) { cache_artist(i); return artist_albums.count; }
int artist_album_at(int artist, int p)
{
    cache_artist(artist);
    return p >= 0 && p < artist_albums.count ? artist_albums.indices[p] : -1;
}
int artist_track_count(int i) { return artist_queue(i).count; }
int artist_track_at(int artist, int position)
{
    const Queue list = artist_queue(artist);
    const int id = position >= 0 && position < list.count ? list.at(position) : -1;
    return trk_alive(id) ? id : -1;
}

void pl_play_track(int id, pl_track_scope_t scope, int group)
{
    if (!trk_alive(id)) return;
    const Queue next = queue_for_scope(id, scope, group);
    start_track(next, next.find(id));
}

void pl_play_album(int album) { pl_play_track(album_first_track(album), PL_TRACKS_ALBUM, album); }
void pl_play_selection() {}
void pl_play_folder() {}

void pl_toggle()
{
    if (play_pending) return;
    if (!playback_detached && matches_track()) {
        if (audio.state == AudioPlaybackState::Playing) {
            local_submit_audio(LocalAudioCommand::Pause, selection);
            return;
        }
        if (audio.state == AudioPlaybackState::Paused) {
            local_submit_audio(LocalAudioCommand::Resume, selection);
            return;
        }
    }
    start_track(queue, queue.position, retained_position_ms);
}

void pl_next(int dir)
{
    try_step(dir < 0 ? -1 : 1);
}
void pl_prev_or_restart()
{
    if (pl_position_ms() > 3000 && audio.seek_supported) pl_seek_ms(0);
    else try_step(-1);
}

void pl_seek_ms(int ms)
{
    if (play_pending || selection == kNoTrack) return;
    const int duration = pl_duration_ms();
    const int target = std::clamp(ms, 0, std::max(0, duration - 1));
    if (playback_detached && duration > 0) {
        retained_position_ms = target;
        checkpoint(true);
    } else if (matches_track() && audio.seek_supported) {
        if (++next_seek_token == 0) ++next_seek_token;
        pending_seek = {};
        if (local_submit_seek(selection, target, next_seek_token)) {
            pending_seek = {next_seek_token, audio.playback_revision, static_cast<uint32_t>(target)};
        }
    }
}

int pl_position_ms()
{
    const uint32_t position = pending_seek.token ? pending_seek.position : retained_position_ms;
    return static_cast<int>(std::min<uint32_t>(position, INT_MAX));
}

int pl_duration_ms()
{
    if (!play_pending && !playback_detached && matches_track() && audio.sample_rate_hz && audio.total_frames) {
        return static_cast<int>(std::min<uint64_t>(audio.total_frames * 1000 / audio.sample_rate_hz, INT_MAX));
    }
    const auto *catalog = catalog_checked ? media_catalog_v2_current() : nullptr;
    if (!catalog || selection >= catalog->track_count) return 0;
    return static_cast<int>(std::min<uint64_t>(catalog->tracks[selection].technical.duration_ms, INT_MAX));
}

bool pl_is_playing() { return !play_pending && !playback_detached && matches_track() && audio.state == AudioPlaybackState::Playing; }
const char *local_playback_notice()
{
    if (!audio.ready && audio.state == AudioPlaybackState::Error) return "Audio unavailable";
    if (!play_pending && matches_track() && audio.state == AudioPlaybackState::Error) {
        if (audio.last_error != ESP_OK) {
            static char err_notice[48];
            snprintf(err_notice, sizeof(err_notice), "Play error: %s", esp_err_to_name(audio.last_error));
            return err_notice;
        }
        return "Could not play track";
    }
    return nullptr;
}
void pl_debug_set_state(int, bool) {}
int pl_lyric_count() { return local_media_lyric_count(selection); }
int pl_lyric_index() { return local_media_lyric_index(selection, pl_position_ms()); }
const char *pl_lyric_line(int index) { return local_media_lyric_line(selection, index); }
const char *pl_lyric_trans(int index) { return local_media_lyric_trans(selection, index); }
bool pl_lyric_timing(int index, int *start_ms, int *end_ms)
{
    return local_media_lyric_timing(selection, index, start_ms, end_ms, pl_duration_ms());
}
const uint8_t *local_cover_pixels(uint16_t *w, uint16_t *h, cover_pixel_format_t *format)
{
    return local_media_cover(selection, w, h, format);
}

bool local_select_bluetooth(int role)
{
    if (role == bluetooth_role) return true;
    AudioStateSnapshot current;
    const bool live = !playback_detached && !play_pending && audio_service_get_snapshot(&current) &&
        current.track_index == selection && current.source == AudioPlaybackSource::Local &&
        (active_audio(current.state) || current.state == AudioPlaybackState::Seeking);
    if (!bt_audio_select(role)) return false;
    bluetooth_role = role;
    pending_seek = {};
    if (live) {
        retained_position_ms = std::min<uint64_t>(current.position_ms, UINT32_MAX);
        bluetooth_resume = current.state == AudioPlaybackState::Playing ||
            (current.state == AudioPlaybackState::Seeking && audio.state != AudioPlaybackState::Paused);
        checkpoint(true);
    } else if (play_pending) {
        bluetooth_resume = true;
    }
    playback_detached = true;
    play_pending = false;
    return true;
}

int local_music_playing_scope() { return queue.scope; }

int local_music_locate(int scope, int *group)
{
    *group = -1;
    if (!trk_alive(selection) || scope < PL_TRACKS_ALL || scope > PL_TRACKS_FOLDER) return -1;
    const auto list = queue_for_scope(selection, static_cast<pl_track_scope_t>(scope),
                                     queue.scope == scope ? queue.group : -1);
    const int row = list.find(selection);
    if (row >= 0) *group = list.group;
    return row;
}

int local_music_folder_count()
{
    build_music_folders();
    return music_folder_count;
}

int local_music_folder_track_count(int folder) { return folder_queue(folder).count; }

const fsnode *local_music_folder_track_at(int folder, int index)
{
    static fsnode row;
    const Queue list = folder_queue(folder);
    MediaTrackViewV2 track;
    if (index < 0 || index >= list.count ||
        !media_catalog_v2_get_track_view(list.at(index), &track) || !track.path) return nullptr;
    const char *name = strrchr(track.path, '/');
    short_name(row.name, sizeof(row.name), name ? name + 1 : track.path);
    strcpy(row.meta, "audio");
    row.track = list.at(index);
    return &row;
}

const char *local_music_folder_name(int folder)
{
    static char name[sizeof(directory.name)];
    const auto list = folder_queue(folder);
    const auto *catalog = media_catalog_v2_current();
    if (!catalog || !list.count) return "";
    constexpr char music_root[] = "/sdcard/MUSIC/";
    const FolderPath parent = folder_path(catalog, list.at(0));
    const char *begin = parent.text;
    const char *end = begin + parent.length;
    if (parent.length >= sizeof(music_root) && strncasecmp(begin, music_root, sizeof(music_root) - 1) == 0) {
        begin += sizeof(music_root) - 1;
    } else {
        begin = end;
        while (begin > parent.text && begin[-1] != '/') --begin;
    }
    size_t length = std::min(static_cast<size_t>(end - begin), sizeof(name) - 1);
    while (length > 0 && (static_cast<unsigned char>(begin[length]) & 0xc0) == 0x80) --length;
    memcpy(name, begin, length);
    name[length] = '\0';
    return name;
}

void local_playback_details(char *out, unsigned capacity)
{
    if (!out || !capacity) return;
    *out = 0;
    MediaTrackViewV2 view;
    if (selection == kNoTrack || !media_catalog_v2_get_track_view(selection, &view)) return;
    const auto &info = view.row->technical;
    snprintf(out, capacity, "%s", media_format_name(view.row->format));
    size_t used = strlen(out);
    if (info.bits_per_sample)
        snprintf(out + used, capacity - used, " · %u-bit", (unsigned)info.bits_per_sample);
    used = strlen(out);
    if (info.sample_rate_hz) {
        const unsigned hz = info.sample_rate_hz;
        const char *separator = info.bits_per_sample ? " / " : " · ";
        if (hz % 1000) snprintf(out + used, capacity - used, "%s%u.%u kHz", separator, hz / 1000, hz % 1000 / 100);
        else snprintf(out + used, capacity - used, "%s%u kHz", separator, hz / 1000);
    }
    used = strlen(out);
    if (info.bitrate_kbps)
        snprintf(out + used, capacity - used, " · %u kbps", (unsigned)info.bitrate_kbps);
    used = strlen(out);
    if (info.bits_per_sample > 16 || info.sample_rate_hz > 48000)
        snprintf(out + used, capacity - used, " · Hi-Res");
}

void pl_set_volume(int volume)
{
    if (usb_mode_current() == USB_DAC) {
        usb_mode_info_t usb;
        usb_mode_info(&usb);
        if (usb.host_volume) return;
    }
    volume = std::clamp(volume, 0, VOL_MAX);
    if (volume == M.volume) return;
    M.volume = volume;
    settings.volume = volume * 5;
    bt_audio_volume(cs43131_playback_effective_percent(settings.volume));
    volume_requested_ms = millis();
    local_submit_volume(settings.volume);
    local_settings_save(settings);
}

static void commit_pb_settings()
{
    cs43131_playback_sanitize(&M.pb);
    local_playback_settings_save(&M.pb);
    bt_audio_volume(cs43131_playback_map_percent(&M.pb, settings.volume));
}

void pl_set_pb_gain(int level)
{
    if (level < 0 || level >= PB_GAIN_COUNT || M.pb.output_level == static_cast<uint8_t>(level)) return;
    M.pb.output_level = static_cast<uint8_t>(level);
    commit_pb_settings();
}

void pl_set_pb_amp(int amp_class)
{
    if (amp_class < 0 || amp_class >= PB_AMP_COUNT || M.pb.amp_class == static_cast<uint8_t>(amp_class)) return;
    M.pb.amp_class = static_cast<uint8_t>(amp_class);
    commit_pb_settings();
}

void pl_set_pb_filter(int filter)
{
    if (filter < 0 || filter >= PB_FILTER_COUNT || M.pb.dac_filter == static_cast<uint8_t>(filter)) return;
    M.pb.dac_filter = static_cast<uint8_t>(filter);
    commit_pb_settings();
}

void pl_set_pb_high_pass(bool enabled)
{
    const uint8_t value = enabled ? 1U : 0U;
    if (M.pb.high_pass == value) return;
    M.pb.high_pass = value;
    commit_pb_settings();
}

void pl_set_pb_balance(int half_db)
{
    const int8_t clamped = static_cast<int8_t>(std::clamp<int>(half_db, -PB_BALANCE_MAX_HALF_DB, PB_BALANCE_MAX_HALF_DB));
    if (M.pb.balance_half_db == clamped) return;
    M.pb.balance_half_db = clamped;
    commit_pb_settings();
}

void pl_set_pb_curve(int curve)
{
    if (curve < 0 || curve >= PB_CURVE_COUNT || M.pb.volume_curve == static_cast<uint8_t>(curve)) return;
    M.pb.volume_curve = static_cast<uint8_t>(curve);
    commit_pb_settings();
}

void pl_set_pb_ramp(int ramp)
{
    if (ramp < 0 || ramp >= PB_RAMP_COUNT || M.pb.volume_ramp == static_cast<uint8_t>(ramp)) return;
    M.pb.volume_ramp = static_cast<uint8_t>(ramp);
    commit_pb_settings();
}

void pl_set_pb_min_volume(int percent)
{
    const uint8_t next = static_cast<uint8_t>(std::clamp<int>(percent, 0, PB_VOL_MIN_MAX_PCT));
    if (M.pb.min_volume == next) return;
    M.pb.min_volume = next;
    commit_pb_settings();
}

void pl_set_pb_max_volume(int percent)
{
    const uint8_t next = static_cast<uint8_t>(std::clamp<int>(percent, PB_VOL_MAX_MIN_PCT, 100));
    if (M.pb.max_volume == next) return;
    M.pb.max_volume = next;
    commit_pb_settings();
}

void pl_set_pb_auto_mute(bool enabled)
{
    const uint8_t value = enabled ? 1U : 0U;
    if (M.pb.auto_mute == value) return;
    M.pb.auto_mute = value;
    commit_pb_settings();
}

void pl_reset_pb_settings()
{
    M.pb = cs43131_playback_defaults();
    commit_pb_settings();
}

void pl_set_accent(int index)
{
    M.accent = std::clamp(index, 0, 3);
    settings.accent = M.accent;
    local_settings_save(settings);
}
int pl_accent_rgb(int index) { return kAccent[std::clamp(index, 0, 3)]; }

void pl_set_shuffle(bool enabled)
{
    M.shuffle = enabled;
    settings.shuffle = enabled;
    local_settings_save(settings);
}

void pl_set_brightness(int percent)
{
    M.brightness = std::clamp(percent, 30, 100);
    settings.brightness = M.brightness;
    local_settings_save(settings);
}

bool local_key_mode() { return settings.key_mode != 0; }

bool local_letter_index_enabled(void) { return settings.letter_index != 0; }

void local_toggle_letter_index(void)
{
    settings.letter_index = !settings.letter_index;
    if (!settings.letter_index) {
        music_index_release();
        music_search_clear();
    }
    local_settings_save(settings);
}

void local_toggle_key_mode()
{
    settings.key_mode = !settings.key_mode;
    local_settings_save(settings);
}

void pl_cycle_sleep()
{
    switch (M.sleep_min) {
    case 0: M.sleep_min = 15; break;
    case 15: M.sleep_min = 30; break;
    case 30: M.sleep_min = 60; break;
    default: M.sleep_min = 0; break;
    }
    M.sleep_left_s = M.sleep_min * 60;
    sleep_deadline_ms = M.sleep_min ? millis() + M.sleep_left_s * 1000 : 0;
}

void pl_cycle_sleep_label(char *out, int n)
{
    if (M.sleep_min) snprintf(out, n, "%d minutes", M.sleep_min);
    else snprintf(out, n, "off");
}
void pl_set_eq(int, int) {}
void pl_apply_preset(int) {}
const char *pl_preset_name(int index) { return index >= 0 && index < 4 ? PRE_NAME[index] : "custom"; }

fsnode *fs_root() { return &directory; }
fsnode *fs_cur() { return &directory; }
void fs_home()
{
    strcpy(path, kMount);
    M.path_n = 0;
    request_directory("files");
}

local_file_state_t local_file_state() { return file_state; }

void local_file_prefetch(int visible_end)
{
    constexpr int ahead = 8;
    if (!file_opened || !file_state.more || file_loading || millis() < file_retry_ms ||
        visible_end + ahead < file_state.count) return;
    file_loading = local_media_request_directory(path, file_state.revision);
    if (!file_loading) {
        file_state.more = false;
        file_state.error = true;
    }
}

void local_file_close()
{
    if (!file_opened) return;
    clear_file_rows();
    file_opened = false;
    local_media_request_directory(nullptr, file_state.revision);
}

const fsnode *local_file_at(int index)
{
    auto *entry = file_row(index);
    if (!entry) return nullptr;
    if (catalog_checked && entry->track == LOCAL_FILE_TRACK_UNRESOLVED) {
        entry->track = track_for_filename(entry->name);
    }
    static fsnode display;
    short_name(display.name, sizeof(display.name), entry->name);
    display.kind = entry->directory ? 1 : 0;
    display.track = entry->track >= 0 ? entry->track : -1;
    strcpy(display.meta, entry->directory ? "folder" : (display.track >= 0 ? "audio" : ""));
    return &display;
}

bool local_file_enter(int index)
{
    const auto *entry = file_row(index);
    if (!entry || !entry->directory) return false;
    const uint32_t length = strlen(path);
    if (length + 1 + strlen(entry->name) >= sizeof(path)) return false;
    snprintf(path + length, sizeof(path) - length, "/%s", entry->name);
    ++M.path_n;
    request_directory(path + length + 1);
    return true;
}

void fs_up()
{
    if (!M.path_n) return;
    *strrchr(path, '/') = '\0';
    --M.path_n;
    request_directory(M.path_n ? strrchr(path, '/') + 1 : "files");
}

bool fs_selected(const fsnode *) { return false; }
void fs_toggle_select(fsnode *) {}
void fs_clear_select() { M.sel_mode = false; M.nsel = 0; }
void fs_delete_selection() {}
int fs_sel_count() { return 0; }

bool pl_tick(int)
{
    if (usb_mode_current() != USB_LOCAL) return false;
    bool changed = update_catalog();
    static uint32_t bt_revision = 0;
    static bool bt_receiving = false;
    bt_audio_info_t bt = {};
    bt_audio_info(&bt);
    if (bt_revision != bt.revision) {
        bt_revision = bt.revision;
        const bool receiving = bt.mode == BT_AUDIO_RECEIVE && bt.state != BT_AUDIO_ERROR;
        if (bt_receiving != receiving) {
            bt_receiving = receiving;
            local_media_suspend_local_artwork(receiving);
        }
        changed = true;
    }
    const AudioStateSnapshot prev_audio = audio;
    const auto previous_state = audio.state;
    const uint32_t previous_seek = audio.seek_revision;
    audio_service_get_snapshot(&audio);
    const bool audio_meta_changed =
        prev_audio.ready != audio.ready ||
        prev_audio.state != audio.state ||
        prev_audio.playback_revision != audio.playback_revision ||
        prev_audio.track_index != audio.track_index ||
        prev_audio.source != audio.source ||
        prev_audio.format != audio.format ||
        prev_audio.last_error != audio.last_error ||
        prev_audio.seek_supported != audio.seek_supported ||
        prev_audio.seek_revision != audio.seek_revision ||
        prev_audio.sample_rate_hz != audio.sample_rate_hz ||
        prev_audio.total_frames != audio.total_frames;
    if (pending_seek.token) {
        const auto result = local_seek_result(pending_seek.token);
        // Acknowledgement can arrive after this tick read the preceding audio snapshot.
        if (!matches_track() || audio.playback_revision != pending_seek.playback_revision ||
            result.state == LocalSeekState::Failed ||
            (result.state == LocalSeekState::Applied && audio.last_seek_request_id == result.request_id)) {
            pending_seek = {};
            changed = true;
        }
    }
    if (audio.ready && (audio.volume_percent == settings.volume || millis() - volume_requested_ms >= 1800)) {
        const int actual = (audio.volume_percent + 2) / 5;
        if (actual != M.volume) {
            M.volume = actual;
            settings.volume = audio.volume_percent;
            bt_audio_volume(settings.volume);
            changed = true;
        }
    }
    if (play_pending) {
        const bool current = matches_track() && audio.playback_revision != play_started_revision;
        if (current && (active_audio(audio.state) || audio.state == AudioPlaybackState::Finished)) {
            playback_detached = play_pending = false;
            changed = true;
        } else if ((current && audio.state == AudioPlaybackState::Error) ||
            (!(current && audio.state == AudioPlaybackState::Preparing) && millis() - play_requested_ms > 12000)) {
            play_pending = false;
            changed = true;
        }
    }
    if (bluetooth_resume && !bt_audio_blocks_local()) {
        if (matches_track() && audio.state == AudioPlaybackState::Playing) {
            bluetooth_resume = playback_detached = false;
            changed = true;
        } else if (start_track(queue, queue.position, retained_position_ms)) {
            changed = true;
        }
    }
    if (!playback_detached && matches_track() && active_audio(audio.state)) {
        retained_position_ms = std::min<uint64_t>(audio.position_ms, UINT32_MAX);
        checkpoint((audio.state == AudioPlaybackState::Paused && previous_state != audio.state) ||
            previous_seek != audio.seek_revision);
    }
    if (!playback_detached && !play_pending && matches_track() &&
        audio.state == AudioPlaybackState::Paused && !bt_audio_blocks_local()) {
        const int64_t now = millis();
        if (paused_since_ms == 0) paused_since_ms = now;
        const int64_t idle_limit_ms = local_screen_is_on() ? 15000 : 2500;
        if (now - paused_since_ms >= idle_limit_ms) {
            checkpoint(true);
            playback_detached = true;
            paused_since_ms = 0;
            local_submit_audio(LocalAudioCommand::Stop, selection);
        }
    } else {
        paused_since_ms = 0;
    }
    if (!play_pending && !playback_detached && matches_track() && audio.state == AudioPlaybackState::Finished &&
        handled_end_revision != audio.playback_revision) {
        handled_end_revision = audio.playback_revision;
        retained_position_ms = 0;
        checkpoint(true);
        if (M.repeat == 2) start_track(queue, queue.position);
        else if (M.repeat == 1 || queue.position + 1 < queue.count) try_step(1);
        changed = true;
    }
    if (sleep_deadline_ms) {
        const int64_t remaining = sleep_deadline_ms - millis();
        M.sleep_left_s = remaining > 0 ? static_cast<int>((remaining + 999) / 1000) : 0;
        if (remaining <= 0) {
            sleep_deadline_ms = 0;
            M.sleep_min = 0;
            if (pl_is_playing()) local_submit_audio(LocalAudioCommand::Pause, selection);
            changed = true;
        }
    }
    const int percent = local_battery_percent();
    if (last_battery != percent) {
        last_battery = percent;
        changed = true;
    }
    if (local_media_poll()) changed = true;
    if (update_files()) changed = true;
    return changed || audio_meta_changed;
}

void local_update_media(bool cover, bool lyrics)
{
    local_media_request(selection, cover, lyrics);
}

bool local_audio_hardware_active()
{
    return play_pending ||
           audio.state == AudioPlaybackState::Playing ||
           audio.state == AudioPlaybackState::Paused ||
           audio.state == AudioPlaybackState::Preparing ||
           audio.state == AudioPlaybackState::Seeking;
}

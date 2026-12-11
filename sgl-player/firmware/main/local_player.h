#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "corner_gesture.h"
#include "cover_format.h"
#include "cs43131_playback_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LOCAL_KEY_NONE, LOCAL_KEY_UP, LOCAL_KEY_DOWN, LOCAL_KEY_SCREEN,
} local_key_t;

typedef struct {
    uint8_t volume;
    uint8_t brightness;
    uint8_t accent;
    uint8_t key_mode;
    uint8_t shuffle;
    uint8_t letter_index;
} local_settings_t;

esp_err_t local_board_init(void);
void local_configure_power_key(void);
esp_err_t local_touch_attach(i2c_master_dev_handle_t *device);
void local_touch_detach(i2c_master_dev_handle_t *device);
esp_err_t local_player_start(void);
local_settings_t local_settings_load(void);
void local_settings_save(local_settings_t settings);
cs43131_playback_settings_t local_playback_settings_load(void);
void local_playback_settings_save(const cs43131_playback_settings_t *settings);
void local_corner_profile_load(corner_profile_t *profile);
void local_corner_profile_save(const corner_profile_t *profile);
bool local_corner_imu_init(void);
bool local_corner_imu_enable(bool enabled);
bool local_corner_imu_read(int16_t accel[3]);
local_key_t local_take_key(void);
int local_battery_percent(void);
bool local_library_scanning(void);
bool local_key_mode(void);
void local_toggle_key_mode(void);
bool local_select_bluetooth(int role);
int local_track_at(int position);
int local_music_playing_scope(void);
int local_music_locate(int scope, int *group);
const uint8_t *local_cover_pixels(uint16_t *width, uint16_t *height, cover_pixel_format_t *format);
const uint8_t *local_thumbnail(int id, bool album, bool request, uint16_t *size);
uint32_t local_thumbnail_revision(void);
typedef struct {
    int album;
    uint32_t generation;
    uint8_t *pixels;
} local_album_detail_t;
bool local_album_detail_request(int album, uint32_t generation);
bool local_album_detail_take(local_album_detail_t *result);
void local_playback_details(char *text, unsigned capacity);
void local_update_media(bool cover, bool lyrics);
const char *local_playback_notice(void);
void local_set_screen_on(bool on);
bool local_screen_is_on(void);
bool local_audio_hardware_active(void);

#ifdef __cplusplus
}

#include "audio_service.h"

struct LocalPlaybackBookmark {
    uint64_t artist_key = 0;
    uint32_t position_ms = 0;
    uint8_t scope = 0;
    char path[512] = {};
};

const LocalPlaybackBookmark &local_bookmark_load();
void local_bookmark_save(uint32_t track, uint32_t position_ms, uint8_t scope, uint64_t artist_key);

enum class LocalAudioCommand : uint8_t { Play, Pause, Resume, Stop, Seek };

enum class LocalSeekState : uint8_t { Pending, Applied, Failed };
struct LocalSeekResult {
    LocalSeekState state = LocalSeekState::Pending;
    uint32_t request_id = 0;
};

bool local_submit_audio(LocalAudioCommand command, uint32_t track, uint32_t position = 0);
bool local_submit_seek(uint32_t track, uint32_t position, uint32_t token);
LocalSeekResult local_seek_result(uint32_t token);
void local_submit_volume(uint8_t percent);
#endif

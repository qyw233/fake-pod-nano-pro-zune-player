#include "local_player.h"

#include <atomic>
#include <cstddef>
#include <cstring>

#include "axp2101.h"
#include "board_pins.h"
#include "bluetooth_audio.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "media_library.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdcard.h"
#include "storage_io.h"
#include "usb_mode.h"
#ifdef SGL_PLAYER_TF_FONTS
#include "tf_font.h"
#endif

esp_err_t local_media_library_load_cached();

namespace {
constexpr char kTag[] = "sgl_local";
constexpr char kNamespace[] = "sgl_local";
constexpr char kSettingsKey[] = "settings1";
constexpr char kLetterIndexKey[] = "letter_index";
constexpr size_t kSettingsBytes = offsetof(local_settings_t, letter_index);
constexpr char kCornersKey[] = "corners1";
constexpr char kBookmarkKey[] = "playback1";
constexpr char kPlaybackSettingsKey[] = "pb_cfg1";
constexpr local_settings_t kDefaults = {50, 60, 0, 0, 0, 0};
constexpr uint32_t kKeyDebounceMs = 25;
constexpr uint32_t kKeyHoldMs = 450;
constexpr uint32_t kPowerPollMs = 50;
constexpr uint32_t kSaveDelayMs = 900;
constexpr uint32_t kPowerOffHoldMs = 1500;
constexpr uint8_t kPowerKeyIrqEnable = 0x41;
constexpr uint8_t kPowerKeyIrqStatus = 0x49;
constexpr uint8_t kPowerKeyReleased = 1U << 0;
constexpr uint8_t kPowerKeyPressed = 1U << 1;
constexpr uint8_t kPowerKeyHeld = 1U << 2;
constexpr uint8_t kPowerKeyIrqs = 0x0f;

struct AudioCommand {
    LocalAudioCommand type;
    uint32_t track;
    uint32_t position;
    uint32_t seek_token = 0;
};

struct BookmarkUpdate {
    uint64_t artist_key = 0;
    uint32_t track = UINT32_MAX;
    uint32_t position = 0;
    uint8_t scope = 0;
};

QueueHandle_t commands;
QueueHandle_t volume_changes;
QueueHandle_t settings_changes;
QueueHandle_t playback_changes;
QueueHandle_t corner_changes;
QueueHandle_t bookmark_changes;
QueueHandle_t keys;
nvs_handle_t settings_handle;
i2c_master_dev_handle_t corner_imu;
i2c_master_dev_handle_t power_key_pmu;
bool power_key_edges_ready;
bool settings_available;
bool aux_available;
std::atomic<bool> scanning{true};
std::atomic<int> battery{-1};
std::atomic<bool> shutting_down{false};
std::atomic<bool> screen_awake{true};
local_settings_t startup_settings = kDefaults;
cs43131_playback_settings_t startup_playback = cs43131_playback_defaults();
LocalPlaybackBookmark startup_bookmark;
portMUX_TYPE seek_lock = portMUX_INITIALIZER_UNLOCKED;
uint32_t seek_token;
LocalSeekResult seek_result;

void seek_complete(uint32_t token, uint32_t request_id, bool success)
{
    portENTER_CRITICAL(&seek_lock);
    if (seek_token == token) {
        seek_result = {success ? LocalSeekState::Applied : LocalSeekState::Failed, request_id};
    }
    portEXIT_CRITICAL(&seek_lock);
}

uint32_t millis()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

void read_settings()
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_OK) err = nvs_open(kNamespace, NVS_READWRITE, &settings_handle);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Settings unavailable: %s", esp_err_to_name(err));
        return;
    }
    settings_available = true;
    local_settings_t stored = {};
    size_t size = kSettingsBytes;
    if (nvs_get_blob(settings_handle, kSettingsKey, &stored, &size) == ESP_OK &&
        size == kSettingsBytes && stored.volume <= 100 && stored.brightness >= 30 &&
        stored.brightness <= 100 && stored.accent < 4 && stored.key_mode < 2 && stored.shuffle < 2) {
        startup_settings = stored;
    }
    uint8_t letter_index = 0;
    if (nvs_get_u8(settings_handle, kLetterIndexKey, &letter_index) == ESP_OK && letter_index <= 1)
        startup_settings.letter_index = letter_index;
    startup_playback = cs43131_playback_defaults();
    cs43131_playback_settings_t stored_pb = {};
    size = sizeof(stored_pb);
    if (nvs_get_blob(settings_handle, kPlaybackSettingsKey, &stored_pb, &size) == ESP_OK &&
        size == sizeof(stored_pb)) {
        cs43131_playback_sanitize(&stored_pb);
        startup_playback = stored_pb;
    }
    cs43131_playback_set_active(&startup_playback);
    size = sizeof(startup_bookmark);
    constexpr size_t header = offsetof(LocalPlaybackBookmark, path);
    if (nvs_get_blob(settings_handle, kBookmarkKey, &startup_bookmark, &size) != ESP_OK ||
        size <= header || size > header + sizeof(startup_bookmark.path) ||
        !memchr(startup_bookmark.path, '\0', size - header)) {
        startup_bookmark = {};
    }
}

void save_settings_blob(const char *key, const void *value, size_t size)
{
    if (!settings_available) return;
    esp_err_t err = nvs_set_blob(settings_handle, key, value, size);
    if (err == ESP_OK) err = nvs_commit(settings_handle);
    if (err != ESP_OK) ESP_LOGW(kTag, "Save settings: %s", esp_err_to_name(err));
}

void save_settings(const local_settings_t &settings)
{
    if (!settings_available) return;
    esp_err_t err = nvs_set_blob(settings_handle, kSettingsKey, &settings, kSettingsBytes);
    if (err == ESP_OK) err = nvs_set_u8(settings_handle, kLetterIndexKey, settings.letter_index);
    if (err == ESP_OK) err = nvs_commit(settings_handle);
    if (err != ESP_OK) ESP_LOGW(kTag, "Save settings: %s", esp_err_to_name(err));
}

void write_bookmark(const BookmarkUpdate &change, bool sample_position)
{
    MediaTrackViewV2 track;
    if (change.track == UINT32_MAX || !media_catalog_v2_get_track_view(change.track, &track) || !track.path) return;
    const size_t len = strlen(track.path);
    LocalPlaybackBookmark record;
    if (len >= sizeof(record.path)) return;
    record.artist_key = change.artist_key;
    record.scope = change.scope;
    record.position_ms = change.position;
    if (sample_position && !bt_audio_blocks_local()) {
        AudioStateSnapshot audio;
        if (audio_service_get_snapshot(&audio) && audio.track_index == change.track &&
            audio.source == AudioPlaybackSource::Local &&
            (audio.state == AudioPlaybackState::Playing || audio.state == AudioPlaybackState::Paused)) {
            record.position_ms = audio.position_ms < UINT32_MAX ? audio.position_ms : UINT32_MAX;
        }
    }
    memcpy(record.path, track.path, len + 1);
    save_settings_blob(kBookmarkKey, &record, offsetof(LocalPlaybackBookmark, path) + len + 1);
}

void scan_card(void *)
{
    MediaLibraryChangeSummary changes;
    esp_err_t err = storage_io_init();
    if (err == ESP_OK) err = sdcard_init();
#ifdef SGL_PLAYER_TF_FONTS
    if (err == ESP_OK) unicode_font_open_tf();
#endif
    if (err == ESP_OK && usb_mode_returning() && !usb_mode_rescan()) {
        err = local_media_library_load_cached();
        if (err == ESP_OK) changes.current_count = media_library_get_count();
        else err = media_library_scan(&changes);
    } else if (err == ESP_OK) {
        err = media_library_scan(usb_mode_returning() ? &changes : nullptr);
    }
    if (err == ESP_OK) {
        const auto *catalog = media_catalog_v2_current();
        unsigned ape_count = 0;
        if (catalog != nullptr) {
            for (uint32_t i = 0; i < catalog->track_count; ++i) {
                ape_count += catalog->tracks[i].format == MediaFormat::APE;
            }
        }
        ESP_LOGI(kTag, "Local catalog ready: %u tracks, APE=%u",
            static_cast<unsigned>(media_library_get_count()), ape_count);
    } else {
        ESP_LOGW(kTag, "Local catalog unavailable: %s", esp_err_to_name(err));
    }
    if (usb_mode_returning()) usb_mode_library_done(err == ESP_OK, changes.added_count, changes.removed_count,
                                                   changes.current_count);
    scanning.store(false, std::memory_order_release);
    vTaskDelete(nullptr);
}

void send_key(local_key_t key)
{
    if (xQueueSend(keys, &key, 0) != pdTRUE) ESP_LOGW(kTag, "Key queue full");
}

struct AuxKey {
    bool armed = false;
    bool raw_pressed = false;
    bool pressed = false;
    bool held = false;
    uint32_t changed_ms = 0;
    uint32_t pressed_ms = 0;

    void poll(uint32_t now)
    {
        if (!aux_available) return;
        const bool raw = gpio_get_level(static_cast<gpio_num_t>(FAKEPOD_AUX_KEY)) == 0;
        if (raw != raw_pressed) {
            raw_pressed = raw;
            changed_ms = now;
        }
        if (!armed) {
            armed = !raw && now - changed_ms >= kKeyDebounceMs;
            return;
        }
        if (raw != pressed && now - changed_ms >= kKeyDebounceMs) {
            pressed = raw;
            if (pressed) {
                held = false;
                pressed_ms = now;
            } else if (!held) {
                send_key(LOCAL_KEY_DOWN);
            }
        }
        if (pressed && raw_pressed && !held && now - pressed_ms >= kKeyHoldMs) {
            held = true;
            send_key(LOCAL_KEY_SCREEN);
        }
    }
};

enum class PowerKeyAction { None, ShortPress, Shutdown };

struct PowerKey {
    bool new_press = false;
    bool long_press = false;
    uint32_t pressed_at = 0;

    PowerKeyAction update(uint8_t status, uint32_t now)
    {
        if (status & kPowerKeyPressed) {
            new_press = true;
            long_press = false;
            pressed_at = now;
        }
        if (!new_press) return PowerKeyAction::None;
        long_press |= (status & kPowerKeyHeld) != 0;
        if (!(status & kPowerKeyReleased)) return PowerKeyAction::None;
        new_press = false;
        return long_press || now - pressed_at >= kPowerOffHoldMs ?
            PowerKeyAction::Shutdown : PowerKeyAction::ShortPress;
    }

    PowerKeyAction poll(uint32_t now)
    {
        uint8_t status = 0;
        if (i2c_bus_read_reg8(power_key_pmu, kPowerKeyIrqStatus, &status) != ESP_OK) return PowerKeyAction::None;
        status &= kPowerKeyIrqs;
        if (!status || i2c_bus_write_reg8(power_key_pmu, kPowerKeyIrqStatus, status) != ESP_OK) {
            return PowerKeyAction::None;
        }
        return update(status, now);
    }
};

void power_off()
{
    bt_audio_select(BT_AUDIO_OFF);
    bt_audio_info_t info;
    const uint32_t began = millis();
    do {
        bt_audio_info(&info);
        if (info.mode == BT_AUDIO_OFF) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    } while (millis() - began < 800);
    if (audio_service_is_ready()) audio_service_stop(true);

    constexpr uint8_t kPmuControl = 0x10;
    constexpr uint8_t kPowerOffRequest = 1U << 0;
    uint8_t control = 0;
    esp_err_t err = i2c_bus_read_reg8(power_key_pmu, kPmuControl, &control);
    if (err == ESP_OK) {
        err = i2c_bus_write_reg8(power_key_pmu, kPmuControl, control | kPowerOffRequest);
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(250));
        ESP_LOGW(kTag, "PMU power-off requested but CPU remains powered");
    } else {
        ESP_LOGW(kTag, "PMU power-off failed: %s", esp_err_to_name(err));
    }
    shutting_down.store(false, std::memory_order_relaxed);
}

void process_command(const AudioCommand &command)
{
    const bool seek = command.type == LocalAudioCommand::Seek;
    if (bt_audio_blocks_local() || shutting_down.load(std::memory_order_relaxed)) {
        if (seek) seek_complete(command.seek_token, 0, false);
        return;
    }
    switch (command.type) {
    case LocalAudioCommand::Pause: audio_service_pause(false); return;
    case LocalAudioCommand::Resume: audio_service_resume(false); return;
    case LocalAudioCommand::Stop: audio_service_stop(false); return;
    case LocalAudioCommand::Play: break;
    case LocalAudioCommand::Seek:
        if (local_seek_result(command.seek_token).state != LocalSeekState::Pending) return;
        break;
    }
    MediaTrackViewV2 media;
    const bool found = media_catalog_v2_get_track_view(command.track, &media);
    if (seek) {
        if (!found || !audio_service_seek_local_async(command.track, media.path, media.row->format,
                &media.row->technical, command.position, command.seek_token, seek_complete)) {
            seek_complete(command.seek_token, 0, false);
        }
        return;
    }
    if (!found) return;
    audio_service_play_track_at(command.track, media.path, media.row->format,
        &media.row->technical, command.position);
}

void control_task(void *)
{
    AuxKey aux;
    PowerKey power_key;
    const uint32_t started = millis();
    uint32_t last_power = started;
    uint32_t last_battery = started - 2000;
    uint32_t save_ms = 0;
    uint32_t playback_save_ms = 0;
    uint32_t bookmark_dirty_at = 0;
    bool settings_dirty = false;
    bool playback_dirty = false;
    bool playback_apply_pending = false;
    bool bookmark_dirty = false;
    local_settings_t settings = startup_settings;
    cs43131_playback_settings_t playback_cfg = startup_playback;
    BookmarkUpdate bookmark;
    int pending_volume = -1;
    usb_mode_t next_mode = USB_LOCAL;
    bool change_usb_mode = false;

    for (;;) {
        const bool awake = screen_awake.load(std::memory_order_relaxed);
        const bool fast_poll = awake || aux.raw_pressed || aux.pressed || power_key.new_press ||
                               settings_dirty || playback_dirty || playback_apply_pending ||
                               bookmark_dirty || pending_volume >= 0;
        AudioCommand command;
        if (xQueueReceive(commands, &command, pdMS_TO_TICKS(fast_poll ? 10 : 50)) == pdTRUE) {
            process_command(command);
        }
        const uint32_t now = millis();
        aux.poll(now);
        if (xQueueReceive(settings_changes, &settings, 0) == pdTRUE) {
            save_ms = now;
            settings_dirty = true;
        }
        if (playback_changes && xQueueReceive(playback_changes, &playback_cfg, 0) == pdTRUE) {
            cs43131_playback_sanitize(&playback_cfg);
            playback_save_ms = now;
            playback_dirty = true;
            playback_apply_pending = true;
        }
        if (xQueueReceive(bookmark_changes, &bookmark, 0) == pdTRUE) {
            bookmark_dirty_at = now;
            bookmark_dirty = true;
        }
        if (usb_mode_take_request(&next_mode)) change_usb_mode = true;
        if (change_usb_mode && !local_library_scanning()) {
            change_usb_mode = false;
            const bool stopped = !audio_service_is_ready() || audio_service_stop(true);
            const bool lock_needed = usb_mode_current() == USB_LOCAL && sdcard_is_mounted();
            const bool locked = stopped && (!lock_needed || storage_io_begin_usb_handoff(pdMS_TO_TICKS(1500)));
            if (locked) {
                if (settings_dirty) save_settings(settings);
                if (playback_dirty) save_settings_blob(kPlaybackSettingsKey, &playback_cfg, sizeof(playback_cfg));
                if (bookmark_dirty) write_bookmark(bookmark, false);
                if (next_mode == USB_STORAGE) {
                    uint64_t total = 0, free_bytes = 0;
                    if (lock_needed && esp_vfs_fat_info("/sdcard", &total, &free_bytes) == ESP_OK)
                        usb_mode_store_space(free_bytes, total);
                    else usb_mode_store_space(0, 0);
                }
                if (lock_needed) storage_io_finish_usb_handoff(true);
                usb_mode_restart(next_mode);
            } else {
                usb_mode_switch_failed();
            }
        }
        corner_profile_t corners;
        if (corner_changes && xQueueReceive(corner_changes, &corners, 0) == pdTRUE) {
            save_settings_blob(kCornersKey, &corners, sizeof(corners));
        }

        if (axp2101_is_ready() && now - last_power >= kPowerPollMs) {
            last_power = now;
            usb_mode_poll();
            PowerKeyAction action = PowerKeyAction::None;
            if (power_key_edges_ready) {
                action = power_key.poll(now);
            } else {
                const auto event = axp2101_take_pwrkey_event();
                if (now - started >= 1200 && event == AXP2101_PWRKEY_SHORT) action = PowerKeyAction::ShortPress;
            }
            if (action == PowerKeyAction::ShortPress) send_key(LOCAL_KEY_UP);
            if (action == PowerKeyAction::Shutdown && usb_mode_current() == USB_LOCAL &&
                !shutting_down.exchange(true, std::memory_order_relaxed)) {
                if (xQueueReceive(settings_changes, &settings, 0) == pdTRUE) settings_dirty = true;
                if (settings_dirty) save_settings(settings);
                settings_dirty = false;
                if (playback_changes && xQueueReceive(playback_changes, &playback_cfg, 0) == pdTRUE) {
                    cs43131_playback_sanitize(&playback_cfg);
                    playback_dirty = true;
                }
                if (playback_dirty) save_settings_blob(kPlaybackSettingsKey, &playback_cfg, sizeof(playback_cfg));
                playback_dirty = false;
                xQueueReceive(bookmark_changes, &bookmark, 0);
                write_bookmark(bookmark, true);
                bookmark_dirty = false;
                power_off();
            }
        }
        if (settings_dirty && now - save_ms >= kSaveDelayMs) {
            save_settings(settings);
            settings_dirty = false;
        }
        if (playback_dirty && now - playback_save_ms >= kSaveDelayMs) {
            save_settings_blob(kPlaybackSettingsKey, &playback_cfg, sizeof(playback_cfg));
            playback_dirty = false;
        }
        if (bookmark_dirty && now - bookmark_dirty_at >= kSaveDelayMs) {
            write_bookmark(bookmark, false);
            bookmark_dirty = false;
        }
        const uint32_t battery_period_ms = awake ? 2000U : 15000U;
        if (axp2101_is_ready() && now - last_battery >= battery_period_ms) {
            last_battery = now;
            battery.store(axp2101_is_battery_connected() ? axp2101_battery_percent() : -1,
                          std::memory_order_relaxed);
        }
        if (!shutting_down.load(std::memory_order_relaxed) && playback_apply_pending &&
            audio_service_is_ready() && audio_service_apply_playback_settings(&playback_cfg, false)) {
            playback_apply_pending = false;
        }
        uint8_t volume;
        if (xQueueReceive(volume_changes, &volume, 0) == pdTRUE) pending_volume = volume;
        if (!shutting_down.load(std::memory_order_relaxed) && pending_volume >= 0 &&
            audio_service_is_ready() && audio_service_set_volume(static_cast<uint8_t>(pending_volume))) {
            pending_volume = -1;
        }
    }
}
} // namespace

esp_err_t local_board_init()
{
    const esp_err_t error = i2c_bus_init();
    if (error == ESP_OK) {
        const esp_err_t pmu = axp2101_init();
        if (pmu != ESP_OK) ESP_LOGW(kTag, "PMU unavailable: %s", esp_err_to_name(pmu));
    }
    gpio_config_t aux = {};
    aux.pin_bit_mask = UINT64_C(1) << FAKEPOD_AUX_KEY;
    aux.mode = GPIO_MODE_INPUT;
    aux.pull_up_en = GPIO_PULLUP_ENABLE;
    aux_available = gpio_config(&aux) == ESP_OK;
    return error;
}

void local_configure_power_key()
{
    if (!axp2101_is_ready()) return;
    constexpr uint8_t kPowerKeyTiming = 0x27;
    constexpr uint8_t kPowerOnMask = 0x03;
    constexpr unsigned kPowerOnPressMs[] = {128, 512, 1000, 2000};
    uint8_t original = 0;
    esp_err_t err = i2c_bus_add_device(FAKEPOD_ADDR_AXP2101, &power_key_pmu);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "AXP2101 power-key device: %s", esp_err_to_name(err));
        return;
    }
    const auto pmu = power_key_pmu;
    if (err == ESP_OK) err = i2c_bus_read_reg8(pmu, kPowerKeyTiming, &original);
    const uint8_t updated = original & ~kPowerOnMask;
    if (err == ESP_OK && original != updated) {
        err = i2c_bus_write_reg8(pmu, kPowerKeyTiming, updated);
        uint8_t readback = 0;
        if (err == ESP_OK) err = i2c_bus_read_reg8(pmu, kPowerKeyTiming, &readback);
        if (err == ESP_OK && readback != updated) err = ESP_ERR_INVALID_RESPONSE;
    }
    if (err == ESP_OK) {
        ESP_LOGI(kTag, "AXP2101 power-on press: %u ms (previously %u ms)",
                 kPowerOnPressMs[0], kPowerOnPressMs[original & kPowerOnMask]);
    } else {
        ESP_LOGW(kTag, "AXP2101 power-on press configuration: %s", esp_err_to_name(err));
    }

    uint8_t irq_enable = 0;
    err = i2c_bus_read_reg8(pmu, kPowerKeyIrqEnable, &irq_enable);
    if (err == ESP_OK) {
        err = i2c_bus_write_reg8(pmu, kPowerKeyIrqEnable, irq_enable | kPowerKeyIrqs);
    }
    if (err == ESP_OK) {
        // The press that powered up the unit happened before the app started.
        err = i2c_bus_write_reg8(pmu, kPowerKeyIrqStatus, kPowerKeyIrqs);
    }
    power_key_edges_ready = err == ESP_OK;
    if (!power_key_edges_ready) {
        ESP_LOGW(kTag, "AXP2101 power-key edges: %s", esp_err_to_name(err));
        i2c_bus_remove_device(&power_key_pmu);
    }
}

esp_err_t local_touch_attach(i2c_master_dev_handle_t *device)
{
    return i2c_bus_add_device_at_speed(0x15, 400000, device);
}

void local_touch_detach(i2c_master_dev_handle_t *device) { (void)i2c_bus_remove_device(device); }

bool local_corner_imu_init()
{
    esp_err_t err = i2c_bus_add_device(FAKEPOD_ADDR_QMI8658, &corner_imu);
    if (err != ESP_OK) return false;
    enum : uint8_t { WhoAmI = 0x00, Ctrl1 = 0x02, Ctrl2 = 0x03, Ctrl7 = 0x08 };
    uint8_t id = 0;
    if (i2c_bus_read_reg8(corner_imu, WhoAmI, &id) == ESP_OK && id == 0x05 &&
        i2c_bus_write_reg8(corner_imu, Ctrl7, 0) == ESP_OK &&
        i2c_bus_write_reg8(corner_imu, Ctrl1, 0x40) == ESP_OK &&  // Burst reads, little-endian.
        i2c_bus_write_reg8(corner_imu, Ctrl2, 0x14) == ESP_OK) {  // +/-4g, 500 Hz accel only.
        return true;
    }
    i2c_bus_remove_device(&corner_imu);
    ESP_LOGW(kTag, "QMI8658 unavailable for screen-off gestures, chip ID 0x%02x", unsigned(id));
    return false;
}

bool local_corner_imu_enable(bool enabled)
{
    // CTRL7 enables only the accelerometer, with the unwired data-ready interrupt disabled.
    return corner_imu && i2c_bus_write_reg8(corner_imu, 0x08, enabled ? 0x21 : 0) == ESP_OK;
}

bool local_corner_imu_read(int16_t accel[3])
{
    const uint8_t start = 0x35;
    uint8_t data[6];
    if (!corner_imu || i2c_master_transmit_receive(corner_imu, &start, 1, data, sizeof(data), 3) != ESP_OK) {
        return false;
    }
    for (unsigned axis = 0; axis < 3; ++axis) {
        accel[axis] = static_cast<int16_t>(uint16_t(data[axis * 2]) | uint16_t(data[axis * 2 + 1]) << 8);
    }
    return true;
}

esp_err_t local_player_start()
{
    read_settings();
    usb_mode_init();
    commands = xQueueCreate(12, sizeof(AudioCommand));
    volume_changes = xQueueCreate(1, sizeof(uint8_t));
    settings_changes = xQueueCreate(1, sizeof(local_settings_t));
    playback_changes = xQueueCreate(1, sizeof(cs43131_playback_settings_t));
    corner_changes = xQueueCreate(1, sizeof(corner_profile_t));
    bookmark_changes = xQueueCreate(1, sizeof(BookmarkUpdate));
    keys = xQueueCreate(8, sizeof(local_key_t));
    if (commands == nullptr || volume_changes == nullptr || settings_changes == nullptr ||
        playback_changes == nullptr || bookmark_changes == nullptr || keys == nullptr) {
        scanning.store(false, std::memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    const bool local = usb_mode_current() == USB_LOCAL;
    const esp_err_t audio_ret = local ? audio_service_start() : ESP_OK;
    if (audio_ret != ESP_OK) ESP_LOGE(kTag, "Audio unavailable: %s", esp_err_to_name(audio_ret));
    else local_submit_volume(startup_settings.volume);
    usb_mode_device_volume(startup_settings.volume);

    // Keep control_task at high priority on Core 0 so track switches, pause, volume,
    // and hardware keys respond immediately without being blocked by audio or UI.
    if (xTaskCreatePinnedToCore(control_task, "sgl_controls", 4608, nullptr, 6, nullptr, 0) != pdPASS) {
        scanning.store(false, std::memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    if (!local) {
        scanning.store(false, std::memory_order_release);
    } else if (xTaskCreatePinnedToCore(scan_card, "sgl_catalog", 10240, nullptr, 2, nullptr, 1) != pdPASS) {
        scanning.store(false, std::memory_order_release);
        return ESP_ERR_NO_MEM;
    }
    return audio_ret;
}

local_settings_t local_settings_load() { return startup_settings; }

const LocalPlaybackBookmark &local_bookmark_load() { return startup_bookmark; }

void local_bookmark_save(uint32_t track, uint32_t position_ms, uint8_t scope, uint64_t artist_key)
{
    const BookmarkUpdate update = {artist_key, track, position_ms, scope};
    if (bookmark_changes) xQueueOverwrite(bookmark_changes, &update);
}

void local_settings_save(local_settings_t settings)
{
    if (settings_changes != nullptr) xQueueOverwrite(settings_changes, &settings);
}

cs43131_playback_settings_t local_playback_settings_load() { return startup_playback; }

void local_playback_settings_save(const cs43131_playback_settings_t *settings)
{
    if (settings != nullptr && playback_changes != nullptr) {
        cs43131_playback_settings_t copy = *settings;
        cs43131_playback_sanitize(&copy);
        xQueueOverwrite(playback_changes, &copy);
    }
}

void local_corner_profile_load(corner_profile_t *profile)
{
    *profile = {};
    if (!settings_available) return;
    size_t size = sizeof(*profile);
    constexpr size_t calibration_only = offsetof(corner_profile_t, radius_px);
    if (nvs_get_blob(settings_handle, kCornersKey, profile, &size) != ESP_OK ||
        (size != sizeof(*profile) && size != calibration_only)) *profile = {};
}

void local_corner_profile_save(const corner_profile_t *profile)
{
    if (corner_changes) xQueueOverwrite(corner_changes, profile);
}

local_key_t local_take_key()
{
    local_key_t key = LOCAL_KEY_NONE;
    if (keys != nullptr) xQueueReceive(keys, &key, 0);
    return key;
}

int local_battery_percent() { return battery.load(std::memory_order_relaxed); }
bool local_library_scanning() { return scanning.load(std::memory_order_acquire); }
void local_set_screen_on(bool on) { screen_awake.store(on, std::memory_order_relaxed); }
bool local_screen_is_on() { return screen_awake.load(std::memory_order_relaxed); }

bool local_submit_audio(LocalAudioCommand command, uint32_t track, uint32_t position)
{
    const AudioCommand request = {command, track, position};
    return commands != nullptr && audio_service_is_ready() && !bt_audio_blocks_local() &&
           !shutting_down.load(std::memory_order_relaxed) && xQueueSend(commands, &request, 0) == pdTRUE;
}

void local_submit_volume(uint8_t percent)
{
    if (usb_mode_current() == USB_DAC) {
        usb_mode_device_volume(percent);
        return;
    }
    if (volume_changes != nullptr) xQueueOverwrite(volume_changes, &percent);
}

bool local_submit_seek(uint32_t track, uint32_t position, uint32_t token)
{
    if (commands == nullptr || !audio_service_is_ready() || bt_audio_blocks_local() ||
        shutting_down.load(std::memory_order_relaxed)) return false;

    portENTER_CRITICAL(&seek_lock);
    seek_token = token;
    seek_result = {};
    portEXIT_CRITICAL(&seek_lock);
    const AudioCommand command = {LocalAudioCommand::Seek, track, position, token};
    return xQueueSend(commands, &command, 0) == pdTRUE;
}

LocalSeekResult local_seek_result(uint32_t token)
{
    portENTER_CRITICAL(&seek_lock);
    const auto result = seek_token == token ? seek_result : LocalSeekResult{LocalSeekState::Failed, 0};
    portEXIT_CRITICAL(&seek_lock);
    return result;
}

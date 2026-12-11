#include "usb_mode.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include "board_pins.h"
#include "driver/sdmmc_host.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"
#include "nvs.h"
#include "sdmmc_cmd.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "tusb.h"
#include "usb_audio.h"

namespace {
constexpr char kTag[] = "player_usb";
constexpr uint32_t kBootMagic = 0x53474c00;
constexpr int kNoRequest = -1;
constexpr uint8_t kSyncCache10 = 0x35;
constexpr uint8_t kPmuStatus1 = 0x00;
constexpr uint8_t kVbusGood = 1U << 5;
RTC_NOINIT_ATTR uint32_t next_boot;
RTC_NOINIT_ATTR uint64_t boot_free_bytes, boot_volume_bytes;
RTC_NOINIT_ATTR bool boot_returning;
usb_mode_t mode = USB_LOCAL;
bool returning;
std::atomic<int> request{kNoRequest};
std::atomic<usb_mode_t> target_mode{USB_LOCAL};
std::atomic<bool> switching, switch_failed, connected, high_speed, ejected, blocked;
std::atomic<bool> usb_suspended, vbus_absent, charging;
std::atomic<bool> read_only, host_volume{true};
std::atomic<bool> rescan{true}, library_done, library_ok;
std::atomic<usb_plug_mode_t> plug_mode{USB_PLUG_MANUAL};
usb_mode_t last_mode = USB_STORAGE;
bool plug_armed;
std::atomic<uint32_t> last_activity, last_write;
portMUX_TYPE transfer_lock = portMUX_INITIALIZER_UNLOCKED;
uint64_t transfer_bytes;
std::atomic<uint32_t> transfer_rate;
uint32_t sample_at, speed_at;
uint64_t previous_bytes;
std::atomic<uint32_t> songs_added, songs_removed, songs_total;
bool installed;
bool pending_eject;
bool removal_prevented;
const char *error;
uint64_t capacity;
sdmmc_host_t sd_host;
sdmmc_card_t card;
tinyusb_msc_storage_handle_t storage;
i2c_master_dev_handle_t pmu;
nvs_handle_t preferences;
bool preferences_open;

// Test/development IDs under Espressif's TinyUSB example VID. Separate products
// keep the host's cached audio and storage configurations independent.
tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x303a, .idProduct = 0,
    .bcdDevice = 0x0100, .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};
char serial[13] = "000000000000";
const char *strings[] = { "\x09\x04", "SGL Player", nullptr, serial, "TF Card" };
constexpr int kMscDescLength = TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN;
#define STORAGE_DESCRIPTOR(packet_size) \
    TUD_CONFIG_DESCRIPTOR(1, 1, 0, kMscDescLength, 0, 100), \
    TUD_MSC_DESCRIPTOR(0, 4, 0x01, 0x81, packet_size)
const uint8_t storage_fs[] = { STORAGE_DESCRIPTOR(64) };
const uint8_t storage_hs[] = { STORAGE_DESCRIPTOR(512) };
#undef STORAGE_DESCRIPTOR

uint32_t millis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

bool cable_power_absent()
{
    if (connected.load() && !usb_suspended.load()) return false;
    if (!pmu) return false;
    // The board routes Type-C VBUS to AXP2101. A USB bus reset can also produce
    // a detach event, so require the PMU to report cable power absent as well.
    uint8_t status = 0;
    return i2c_bus_read_reg8(pmu, kPmuStatus1, &status) == ESP_OK && (status & kVbusGood) == 0;
}

bool storage_can_leave() { return error || ejected.load() || cable_power_absent(); }

bool save_preference(const char *name, bool value)
{
    return preferences_open && nvs_set_u8(preferences, name, value) == ESP_OK &&
           nvs_commit(preferences) == ESP_OK;
}

void note_transfer(uint32_t bytes, bool write)
{
    portENTER_CRITICAL(&transfer_lock);
    transfer_bytes += bytes;
    portEXIT_CRITICAL(&transfer_lock);
    const uint32_t now = millis();
    last_activity.store(now);
    if (write) last_write.store(now);
}

uint64_t bytes_transferred()
{
    portENTER_CRITICAL(&transfer_lock);
    const uint64_t result = transfer_bytes;
    portEXIT_CRITICAL(&transfer_lock);
    return result;
}

void on_usb_event(tinyusb_event_t *event, void *)
{
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        high_speed.store(tud_speed_get() == TUSB_SPEED_HIGH);
        vbus_absent.store(false);
        connected.store(true);
        usb_suspended.store(false);
        usb_audio_connected(true);
        break;
    case TINYUSB_EVENT_DETACHED:
        connected.store(false);
        usb_audio_detached();
        removal_prevented = false;
        break;
    case TINYUSB_EVENT_SUSPENDED:
        usb_suspended.store(true);
        usb_audio_connected(false);
        break;
    case TINYUSB_EVENT_RESUMED:
        usb_suspended.store(false);
        usb_audio_connected(connected.load());
        break;
    }
}

esp_err_t open_storage()
{
    sd_host = SDMMC_HOST_DEFAULT();
    sd_host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.clk = static_cast<gpio_num_t>(FAKEPOD_SD_CLK);
    slot.cmd = static_cast<gpio_num_t>(FAKEPOD_SD_CMD);
    slot.d0 = static_cast<gpio_num_t>(FAKEPOD_SD_D0);
    slot.d1 = static_cast<gpio_num_t>(FAKEPOD_SD_D1);
    slot.d2 = static_cast<gpio_num_t>(FAKEPOD_SD_D2);
    slot.d3 = static_cast<gpio_num_t>(FAKEPOD_SD_D3);
    esp_err_t err = sd_host.init();
    if (err != ESP_OK) return err;
    err = sdmmc_host_init_slot(sd_host.slot, &slot);
    if (err == ESP_OK) err = sdmmc_card_init(&sd_host, &card);
    if (err != ESP_OK) return err;

    tinyusb_msc_driver_config_t driver = {};
    driver.user_flags.auto_mount_off = 1;
    err = tinyusb_msc_install_driver(&driver);
    if (err != ESP_OK) return err;
    tinyusb_msc_storage_config_t config = {};
    config.medium.card = &card;
    config.mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB;
    config.fat_fs.do_not_format = true;
    err = tinyusb_msc_new_storage_sdmmc(&config, &storage);
    if (err == ESP_OK) capacity = static_cast<uint64_t>(card.csd.capacity) * card.csd.sector_size;
    return err;
}

bool medium_available(uint8_t lun)
{
    if (!blocked.load()) return true;
    tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY, 0x3a, 0);
    return false;
}
} // namespace

void usb_mode_init()
{
    const uint32_t boot = next_boot;
    next_boot = 0;
    if (esp_reset_reason() == ESP_RST_SW && (boot & ~0xffU) == kBootMagic && (boot & 0xffU) <= USB_DAC) {
        mode = static_cast<usb_mode_t>(boot & 0xffU);
        returning = mode == USB_LOCAL && boot_returning;
    }
    if (mode != USB_STORAGE) usb_mode_store_space(0, 0);
    preferences_open = nvs_open("sgl_usb", NVS_READWRITE, &preferences) == ESP_OK;
    if (preferences_open) {
        uint8_t value;
        if (nvs_get_u8(preferences, "read_only", &value) == ESP_OK) read_only.store(value != 0);
        if (nvs_get_u8(preferences, "host_volume", &value) == ESP_OK) host_volume.store(value != 0);
        if (nvs_get_u8(preferences, "rescan", &value) == ESP_OK) rescan.store(value != 0);
        if (nvs_get_u8(preferences, "plug_mode", &value) == ESP_OK && value <= USB_PLUG_LAST)
            plug_mode.store(static_cast<usb_plug_mode_t>(value));
        if (nvs_get_u8(preferences, "last_mode", &value) == ESP_OK && value >= USB_STORAGE && value <= USB_DAC)
            last_mode = static_cast<usb_mode_t>(value);
    }
    (void)i2c_bus_add_device(FAKEPOD_ADDR_AXP2101, &pmu);
    usb_audio_host_volume(host_volume.load());
}

usb_mode_t usb_mode_current() { return mode; }

void usb_mode_start()
{
    if (mode == USB_LOCAL) return;
    esp_err_t err = mode == USB_STORAGE ? open_storage() : usb_audio_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Mode %d setup failed: %s", mode, esp_err_to_name(err));
        error = mode == USB_STORAGE ? "TF card unavailable" : "DAC unavailable";
        return;
    }

    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }
    tinyusb_config_t config = TINYUSB_DEFAULT_CONFIG(on_usb_event);
    device.idProduct = mode == USB_STORAGE ? 0x4002 : 0x4010;
    if (mode == USB_STORAGE) device.bDeviceClass = device.bDeviceSubClass = device.bDeviceProtocol = 0;
    strings[2] = mode == USB_STORAGE ? "SGL Player Storage" : "SGL Player USB DAC";
    config.descriptor.device = &device;
    config.descriptor.string = strings;
    config.descriptor.string_count = sizeof(strings) / sizeof(strings[0]);
    const auto audio = usb_audio_descriptors();
    config.descriptor.full_speed_config = mode == USB_STORAGE ? storage_fs : audio.full_speed;
    config.descriptor.high_speed_config = mode == USB_STORAGE ? storage_hs : audio.high_speed;
    err = tinyusb_driver_install(&config);
    installed = err == ESP_OK;
    if (!installed) {
        ESP_LOGE(kTag, "USB driver install failed: %s", esp_err_to_name(err));
        error = "USB initialization failed";
    }
}

void usb_mode_poll()
{
    const uint32_t now = millis();
    if (now - sample_at < 200) return;
    sample_at = now;
    uint8_t status[2];
    if (pmu && i2c_bus_read_bytes(pmu, kPmuStatus1, status, sizeof(status)) == ESP_OK) {
        const bool power = (status[0] & kVbusGood) != 0;
        charging.store(power && ((status[1] >> 5) & 3U) == 1U);
        vbus_absent.store(!power && (usb_suspended.load() || !connected.load()));
        if (!power) plug_armed = true;
        else if (plug_armed && mode == USB_LOCAL && plug_mode.load() != USB_PLUG_MANUAL) {
            plug_armed = false;
            const auto setting = plug_mode.load();
            const auto target = setting == USB_PLUG_LAST ? last_mode : setting == USB_PLUG_DAC ? USB_DAC : USB_STORAGE;
            (void)usb_mode_request(target);
        }
    } else {
        vbus_absent.store(false);
        charging.store(false);
    }

    if (mode == USB_STORAGE && now - speed_at >= 500) {
        const uint64_t bytes = bytes_transferred();
        transfer_rate.store(static_cast<uint32_t>((bytes - previous_bytes) * 1000 / (now - speed_at)));
        previous_bytes = bytes;
        speed_at = now;
    }
}

void usb_mode_info(usb_mode_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->mode = mode;
    info->connected = connected.load() && !vbus_absent.load();
    info->high_speed = high_speed.load();
    info->ejected = ejected.load();
    info->can_leave = mode != USB_STORAGE || error || info->ejected ||
                      vbus_absent.load();
    info->switching = switching.load();
    info->switch_failed = switch_failed.load();
    info->read_only = read_only.load();
    info->host_volume = host_volume.load();
    info->rescan = rescan.load();
    info->charging = charging.load();
    info->returning = returning;
    info->library_done = library_done.load();
    info->library_ok = library_ok.load();
    info->plug_mode = plug_mode.load();
    info->target = target_mode.load();
    info->songs_added = songs_added.load();
    info->songs_removed = songs_removed.load();
    info->songs_total = songs_total.load();
    info->capacity = capacity;
    info->error = error;
    const uint32_t now = millis();
    const uint32_t activity = last_activity.load();
    const uint32_t write = last_write.load();
    info->volume_bytes = write ? 0 : boot_volume_bytes;
    info->free_bytes = write ? 0 : boot_free_bytes;
    info->transfer_bytes = bytes_transferred();
    info->transfer_rate = transfer_rate.load();
    info->busy = info->connected && !info->ejected && activity && now - activity < 650;
    info->writing = info->busy && write && now - write < 650;
    usb_audio_info(info);
}

bool usb_mode_request(usb_mode_t target)
{
    if (target == mode || (mode == USB_STORAGE && !ejected.load() && !error &&
        !vbus_absent.load()) || switching.exchange(true)) return false;
    target_mode.store(target);
    switch_failed.store(false);
    request.store(target);
    return true;
}

bool usb_mode_take_request(usb_mode_t *target)
{
    const int next = request.exchange(kNoRequest);
    if (next == kNoRequest) return false;
    *target = static_cast<usb_mode_t>(next);
    return true;
}

void usb_mode_switch_failed()
{
    switch_failed.store(true);
    switching.store(false);
}

void usb_mode_restart(usb_mode_t target)
{
    if (mode == USB_STORAGE && !storage_can_leave()) {
        usb_mode_switch_failed();
        return;
    }
    if (mode == USB_DAC) usb_audio_stop();
    if (installed) {
        tud_disconnect();
        vTaskDelay(pdMS_TO_TICKS(120));
        if (tinyusb_driver_uninstall() != ESP_OK) {
            usb_mode_switch_failed();
            return;
        }
        installed = false;
        connected.store(false);
    }
    if (storage && tinyusb_msc_delete_storage(storage) != ESP_OK) {
        usb_mode_switch_failed();
        return;
    }
    // The next local boot still handles the catalog if storage exited into DAC mode.
    boot_returning = mode == USB_STORAGE || (mode == USB_DAC && boot_returning);
    if (target != USB_LOCAL && preferences_open && nvs_set_u8(preferences, "last_mode", target) == ESP_OK)
        (void)nvs_commit(preferences);
    next_boot = kBootMagic | target;
    esp_restart();
}

bool usb_mode_set_read_only(bool enabled)
{
    if ((mode == USB_STORAGE && !storage_can_leave()) || !save_preference("read_only", enabled)) return false;
    read_only.store(enabled);
    return true;
}

bool usb_mode_set_host_volume(bool enabled)
{
    if (!save_preference("host_volume", enabled)) return false;
    host_volume.store(enabled);
    usb_audio_host_volume(enabled);
    return true;
}

void usb_mode_device_volume(uint8_t volume) { usb_audio_device_volume(volume); }

bool usb_mode_set_rescan(bool enabled)
{
    if (!save_preference("rescan", enabled)) return false;
    rescan.store(enabled);
    return true;
}

bool usb_mode_cycle_plug_mode()
{
    const auto next = static_cast<usb_plug_mode_t>((plug_mode.load() + 1) % 4);
    if (!preferences_open || nvs_set_u8(preferences, "plug_mode", next) != ESP_OK || nvs_commit(preferences) != ESP_OK)
        return false;
    plug_mode.store(next);
    return true;
}

bool usb_mode_returning() { return returning; }
bool usb_mode_rescan() { return rescan.load(); }

void usb_mode_library_done(bool ok, uint32_t added, uint32_t removed, uint32_t total)
{
    songs_added.store(added);
    songs_removed.store(removed);
    songs_total.store(total);
    library_ok.store(ok);
    library_done.store(true);
}

void usb_mode_store_space(uint64_t free_bytes, uint64_t volume_bytes)
{
    boot_free_bytes = free_bytes;
    boot_volume_bytes = volume_bytes;
}

extern "C" bool __real_tud_msc_test_unit_ready_cb(uint8_t lun);
extern "C" int32_t __real_tud_msc_read10_cb(uint8_t, uint32_t, uint32_t, void *, uint32_t);
extern "C" int32_t __real_tud_msc_write10_cb(uint8_t, uint32_t, uint32_t, uint8_t *, uint32_t);

extern "C" bool __wrap_tud_msc_test_unit_ready_cb(uint8_t lun)
{
    return medium_available(lun) && __real_tud_msc_test_unit_ready_cb(lun);
}

extern "C" bool tud_msc_is_writable_cb(uint8_t)
{
    return !read_only.load() && !blocked.load();
}

extern "C" bool tud_msc_prevent_allow_medium_removal_cb(uint8_t, uint8_t prohibit, uint8_t)
{
    removal_prevented = prohibit != 0;
    return true;
}

extern "C" bool tud_msc_start_stop_cb(uint8_t lun, uint8_t, bool start, bool load_eject)
{
    if (!load_eject || start || blocked.load()) return true;
    if (removal_prevented) {
        tud_msc_set_sense(lun, SCSI_SENSE_ILLEGAL_REQUEST, 0x53, 2);
        return false;
    }
    const uint8_t synchronize[16] = {kSyncCache10};
    if (tud_msc_scsi_cb(lun, synchronize, nullptr, 0) < 0) return false;
    blocked.store(true);
    pending_eject = true;
    return true;
}

extern "C" void tud_msc_scsi_complete_cb(uint8_t, const uint8_t command[16])
{
    if (command[0] == SCSI_CMD_START_STOP_UNIT && pending_eject) {
        pending_eject = false;
        ejected.store(true);
    }
}

extern "C" int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                           void *buffer, uint32_t size)
{
    if (!medium_available(lun)) return -1;
    const int32_t result = __real_tud_msc_read10_cb(lun, lba, offset, buffer, size);
    if (result == TUD_MSC_RET_ASYNC || result > 0) note_transfer(result > 0 ? result : size, false);
    return result;
}

extern "C" int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                            uint8_t *buffer, uint32_t size)
{
    if (!medium_available(lun)) return -1;
    if (read_only.load()) {
        tud_msc_set_sense(lun, SCSI_SENSE_DATA_PROTECT, 0x27, 0);
        return -1;
    }
    const int32_t result = __real_tud_msc_write10_cb(lun, lba, offset, buffer, size);
    if (result == TUD_MSC_RET_ASYNC || result > 0) note_transfer(result > 0 ? result : size, true);
    return result;
}

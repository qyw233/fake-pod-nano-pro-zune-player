#include "cs43131.h"

#include "audio_rate_profile.h"
#include "board_pins.h"
#include "cs43131_playback_settings.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2c_bus.h"

// This hook is supplied by the existing transport when there is no analog sink.
extern "C" __attribute__((weak)) bool cs43131_output_bypassed(void) { return false; }

namespace {
constexpr char TAG[] = "DAC";
constexpr int kI2cTimeoutMs = 100;
constexpr uint32_t kId = 0x010000;
constexpr uint32_t kRevision = 0x010004;
constexpr uint32_t kSubrevision = 0x010005;
constexpr uint32_t kClock = 0x010006;
constexpr uint32_t kAspRate = 0x01000B;
constexpr uint32_t kAspSampleSize = 0x01000C;
constexpr uint32_t kPadConfig = 0x01000D;
constexpr uint32_t kPopFreeAccess = 0x010010;
constexpr uint32_t kPower = 0x020000;
constexpr uint32_t kCrystal = 0x020052;
constexpr uint32_t kPllStart = 0x030001;
constexpr uint32_t kPllMode = 0x03001B;
constexpr uint32_t kAspN = 0x040010;
constexpr uint32_t kAspM = 0x040012;
constexpr uint32_t kAspHighTime = 0x040014;
constexpr uint32_t kAspPeriod = 0x040016;
constexpr uint32_t kAspClock = 0x040018;
constexpr uint32_t kAspFrame = 0x040019;
constexpr uint32_t kAspLocationLeft = 0x050000;
constexpr uint32_t kAspLocationRight = 0x050001;
constexpr uint32_t kAspChannelLeft = 0x05000A;
constexpr uint32_t kAspChannelRight = 0x05000B;
constexpr uint32_t kHpOutput = 0x080000;
constexpr uint32_t kPopFreeHp = 0x080032;
constexpr uint32_t kPcmFilter = 0x090000;
constexpr uint32_t kVolumeRight = 0x090001;
constexpr uint32_t kVolumeLeft = 0x090002;
constexpr uint32_t kPcmPath = 0x090003;
constexpr uint32_t kPcmPolarity = 0x090004;
constexpr uint32_t kClassH = 0x0B0000;
constexpr uint32_t kHpDetect = 0x0D0000;
constexpr uint32_t kStatus = 0x0F0000;
constexpr uint32_t kAspStatus = 0x0F0001;
constexpr uint32_t kStatusMask = 0x0F0010;

constexpr uint8_t kDownAsp = 0x40;
constexpr uint8_t kDownHp = 0x10;
constexpr uint8_t kDownCrystal = 0x08;
constexpr uint8_t kDownPll = 0x04;
constexpr uint8_t kHpDownDone = 0x01;
constexpr uint8_t kPllError = 0x02;
constexpr uint8_t kPllReady = 0x04;
constexpr uint8_t kCrystalError = 0x08;
constexpr uint8_t kCrystalReady = 0x10;
constexpr uint8_t kClockRco = 0x06;
constexpr uint8_t kClockPll44 = 0x05;
constexpr uint8_t kClockCrystal48 = 0x00;
constexpr uint8_t kMutedChannels = 0x03;
constexpr uint8_t kStartupVolume = 40; // -20 dB while the path is still muted.
constexpr uint32_t kCrystalHz = 24576000;
constexpr uint32_t kPll44Hz = 22579200;

struct RegisterByte {
    uint32_t address;
    uint8_t value;
};

i2c_master_dev_handle_t device;
bool ready;
uint8_t revision;
uint8_t subrevision;
bool hp_shutdown_pending;

template <size_t Size>
esp_err_t write_sequence(const RegisterByte (&sequence)[Size])
{
    for (const RegisterByte &item : sequence) {
        ESP_RETURN_ON_ERROR(cs43131_write_reg(item.address, item.value), TAG,
                            "write 0x%06lx", static_cast<unsigned long>(item.address));
    }
    return ESP_OK;
}

esp_err_t reset()
{
    const auto pin = static_cast<gpio_num_t>(FAKEPOD_DAC_RST);
    gpio_config_t config = {};
    config.pin_bit_mask = 1ULL << pin;
    config.mode = GPIO_MODE_OUTPUT;
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "configure RESET");
    ESP_RETURN_ON_ERROR(gpio_set_level(pin, 0), TAG, "assert RESET");
    vTaskDelay(pdMS_TO_TICKS(2) + 1);
    ESP_RETURN_ON_ERROR(gpio_set_level(pin, 1), TAG, "release RESET");
    // CS43131 needs a control-port settling interval after RESET is released.
    vTaskDelay(pdMS_TO_TICKS(3) + 1);
    return ESP_OK;
}

esp_err_t identify()
{
    static constexpr uint8_t expected[] = {0x43, 0x13, 0x10};
    for (size_t i = 0; i < sizeof(expected); ++i) {
        uint8_t actual = 0;
        const esp_err_t err = cs43131_read_reg(kId + i, &actual);
        if (err != ESP_OK) return err;
        if (actual != expected[i]) return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = cs43131_read_reg(kRevision, &revision);
    if (err == ESP_OK) err = cs43131_read_reg(kSubrevision, &subrevision);
    if (err == ESP_OK) {
        // INT is not routed to the MCU. Enable the events consumed by I2C polling.
        err = cs43131_write_reg(kStatusMask, static_cast<uint8_t>(~(kCrystalReady |
            kCrystalError | kPllReady | kPllError | kHpDownDone)));
    }
    return err;
}

esp_err_t clear_status()
{
    uint8_t discarded = 0;
    return cs43131_read_reg(kStatus, &discarded);
}

esp_err_t wait_status(uint8_t success, uint8_t failure, uint32_t timeout_ms)
{
    const int64_t deadline = esp_timer_get_time() + 1000LL * timeout_ms;
    do {
        uint8_t status = 0;
        const esp_err_t err = cs43131_read_reg(kStatus, &status);
        if (err != ESP_OK) return err;
        if (status & failure) return ESP_FAIL;
        if (status & success) return ESP_OK;
        vTaskDelay(1);
    } while (esp_timer_get_time() < deadline);
    return ESP_ERR_TIMEOUT;
}

esp_err_t start_clock(bool family44, uint8_t power, bool lite_pcm)
{
#if SGL_PLAYER_CS43131_LITE_DEFAULTS
    lite_pcm = true;
#endif
    const uint8_t bias = lite_pcm ? 0x04 : 0x06;
    ESP_RETURN_ON_ERROR(cs43131_write_reg(kCrystal, bias), TAG, "set crystal bias");
    ESP_RETURN_ON_ERROR(clear_status(), TAG, "clear crystal status");
    power &= ~kDownCrystal;
    ESP_RETURN_ON_ERROR(cs43131_write_reg(kPower, power), TAG, "enable crystal");
    ESP_RETURN_ON_ERROR(wait_status(kCrystalReady, kCrystalError, 20), TAG, "crystal not ready");

    if (family44) {
        // DS1155F2 Table 4-4: 24.576 MHz XTAL -> 22.5792 MHz PLL.
        constexpr RegisterByte pll[] = {
            {0x040002, 0x03}, {0x030008, 0x0A},
            {0x030002, 0x00}, {0x030003, 0x00}, {0x030004, 0x80},
            {0x030005, 0x49}, {0x03000A, 0x76},
        };
        ESP_RETURN_ON_ERROR(cs43131_write_reg(kPower, power & ~kDownPll), TAG, "enable PLL");
        ESP_RETURN_ON_ERROR(write_sequence(pll), TAG, "set PLL coefficients");
        uint8_t mode = 0;
        ESP_RETURN_ON_ERROR(cs43131_read_reg(kPllMode, &mode), TAG, "read PLL mode");
        // PLL_MODE=1 bypasses the 500/512 factor in the PLL equation.
        ESP_RETURN_ON_ERROR(cs43131_write_reg(kPllMode, mode | 0x02), TAG, "set PLL mode");
        ESP_RETURN_ON_ERROR(clear_status(), TAG, "clear PLL status");
        ESP_RETURN_ON_ERROR(cs43131_write_reg(kPllStart, 0x01), TAG, "start PLL");
        ESP_RETURN_ON_ERROR(wait_status(kPllReady, kPllError, 20), TAG, "PLL did not lock");
    }

    const uint8_t requested = family44 ? kClockPll44 : kClockCrystal48;
    ESP_RETURN_ON_ERROR(cs43131_write_reg(kClock, requested), TAG, "select playback clock");
    esp_rom_delay_us(150);
    uint8_t selected = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kClock, &selected), TAG, "read playback clock");
    if ((selected & 0x07) != requested) return ESP_ERR_INVALID_RESPONSE;
    ESP_LOGI(TAG, "MCLK_INT=%lu Hz, source=%s", static_cast<unsigned long>(family44 ? kPll44Hz : kCrystalHz),
             family44 ? "PLL (locked)" : "crystal");
    return ESP_OK;
}

esp_err_t stop_clock(uint8_t power)
{
    ESP_RETURN_ON_ERROR(cs43131_write_reg(kClock, kClockRco), TAG, "select standby clock");
    esp_rom_delay_us(150);
    if ((power & kDownPll) == 0) {
        ESP_RETURN_ON_ERROR(cs43131_write_reg(kPllStart, 0x00), TAG, "stop PLL");
    }
    return cs43131_write_reg(kPower, power | kDownPll | kDownCrystal);
}

esp_err_t configure_asp(const AudioRateProfile &profile, bool family44, PcmOutputFormat format, bool lite_pcm)
{
    const uint8_t channel_size = format.data_bits / 8 - 1;
    const uint8_t sample_size = lite_pcm ? (0x04 | (3 - channel_size)) : 0x04;
    const auto divider = static_cast<uint8_t>((family44 ? kPll44Hz : kCrystalHz) /
                                             (2U * format.slot_bits * profile.sample_rate_hz));
    const uint8_t ws_high = format.slot_bits - 1;
    const uint8_t ws_period = 2 * format.slot_bits - 1;
    const RegisterByte asp[] = {
        {kAspRate, profile.cs43131_asp_sprate}, {kAspSampleSize, sample_size},
#if SGL_PLAYER_CS43131_LITE_DEFAULTS
        {kPadConfig, 0x02},
#endif
        {kAspN, 0x01}, {kAspN + 1, 0x00}, {kAspM, divider}, {kAspM + 1, 0x00},
        {kAspHighTime, ws_high}, {kAspHighTime + 1, 0}, {kAspPeriod, ws_period}, {kAspPeriod + 1, 0},
        {kAspClock, 0x0C}, {kAspFrame, 0x0A}, // ASP slave, Philips stereo I2S.
        {kAspLocationLeft, 0}, {kAspLocationRight, 0},
        {kAspChannelLeft, static_cast<uint8_t>(0x04 | channel_size)},
        {kAspChannelRight, static_cast<uint8_t>(0x0C | channel_size)},
    };
    return write_sequence(asp);
}

esp_err_t prepare_pcm(uint32_t rate, PcmOutputFormat format, bool lite_pcm)
{
    if (cs43131_output_bypassed()) return ESP_OK;
    AudioRateProfile profile = {};
    if (!audio_rate_profile_get(rate, &profile)) return ESP_ERR_NOT_SUPPORTED;
    if (!ready || hp_shutdown_pending) {
        if (ready && cs43131_finish_pcm_playback() != ESP_OK) {
            // A caller can already have stopped BCLK after the shutdown timeout.
            // Reset the stalled path before attempting to bring up the next stream.
            ESP_LOGW(TAG, "Resetting DAC after incomplete headphone shutdown");
            ready = false;
        }
        ESP_RETURN_ON_ERROR(cs43131_init(), TAG, "recover DAC before PCM setup");
    }
    const bool family44 = rate % 44100U == 0;
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read power before clock setup");
    if ((power & (kDownAsp | kDownHp)) != (kDownAsp | kDownHp)) return ESP_ERR_INVALID_STATE;
    // Return through RCO if a previous attempt left the clock running.
    if ((power & (kDownPll | kDownCrystal)) != (kDownPll | kDownCrystal)) {
        ESP_RETURN_ON_ERROR(stop_clock(power), TAG, "reset clock before reconfiguration");
        power |= kDownPll | kDownCrystal;
    }
    esp_err_t err = start_clock(family44, power, lite_pcm);
    if (err == ESP_OK) err = configure_asp(profile, family44, format, lite_pcm);
    if (err != ESP_OK) {
        (void)cs43131_finish_pcm_playback();
        ESP_LOGE(TAG, "PCM setup failed at %lu Hz: %s", static_cast<unsigned long>(rate), esp_err_to_name(err));
    }
    return err;
}

esp_err_t write_playback_profile()
{
    uint8_t class_h = 0, output = 0;
    cs43131_playback_output_regs(&class_h, &output);
    const RegisterByte settings[] = {
        {kPcmFilter, cs43131_playback_filter_reg()},
        {kClassH, class_h}, {kHpOutput, output},
    };
    return write_sequence(settings);
}

esp_err_t enable_headphone(uint8_t power)
{
    // DS1155F2 Example 5-5, pop-free PCM headphone power-up.
    const RegisterByte unlock[] = {{kPopFreeAccess, 0x99}, {kPopFreeHp, 0x20}};
    esp_err_t err = write_sequence(unlock);
    if (err == ESP_OK) {
        err = cs43131_write_reg(kPower, power & ~kDownHp);
        if (err == ESP_OK) vTaskDelay(pdMS_TO_TICKS(12) + 1);
    }
    const esp_err_t clear_hp = cs43131_write_reg(kPopFreeHp, 0x00);
    const esp_err_t relock = cs43131_write_reg(kPopFreeAccess, 0x00);
    if (err != ESP_OK) return err;
    return clear_hp != ESP_OK ? clear_hp : relock;
}

esp_err_t disable_headphone(uint8_t power)
{
    if (!(power & kDownHp)) {
        ESP_RETURN_ON_ERROR(clear_status(), TAG, "clear headphone status");
        // Keep pending across I2C/time-out failures so ASP is never stopped
        // simply because the power-down request bit was already written.
        hp_shutdown_pending = true;
        ESP_RETURN_ON_ERROR(cs43131_write_reg(kPower, power | kDownHp), TAG, "disable headphone stage");
    }
    if (!hp_shutdown_pending) return ESP_OK;
    ESP_RETURN_ON_ERROR(wait_status(kHpDownDone, 0, 100), TAG, "headphone power-down incomplete");
    hp_shutdown_pending = false;
    return ESP_OK;
}
} // namespace

esp_err_t cs43131_read_reg(uint32_t address, uint8_t *value)
{
    if (value == nullptr || address > 0xFFFFFF) return ESP_ERR_INVALID_ARG;
    if (device == nullptr) return ESP_ERR_INVALID_STATE;
    // MAP is a 24-bit address followed by the no-increment control byte.
    // The single-register read sequence writes MAP, issues STOP, then reads.
    const uint8_t map[] = {static_cast<uint8_t>(address >> 16), static_cast<uint8_t>(address >> 8),
                           static_cast<uint8_t>(address), 0x00};
    const esp_err_t err = i2c_master_transmit(device, map, sizeof(map), kI2cTimeoutMs);
    return err == ESP_OK ? i2c_master_receive(device, value, 1, kI2cTimeoutMs) : err;
}

esp_err_t cs43131_write_reg(uint32_t address, uint8_t value)
{
    if (address > 0xFFFFFF) return ESP_ERR_INVALID_ARG;
    if (device == nullptr) return ESP_ERR_INVALID_STATE;
    const uint8_t bytes[] = {static_cast<uint8_t>(address >> 16), static_cast<uint8_t>(address >> 8),
                             static_cast<uint8_t>(address), 0x00, value};
    return i2c_master_transmit(device, bytes, sizeof(bytes), kI2cTimeoutMs);
}

esp_err_t cs43131_init()
{
    if (ready) return ESP_OK;
    if (device != nullptr) {
        ESP_RETURN_ON_ERROR(i2c_bus_remove_device(&device), TAG, "remove previous DAC handle");
    }
    ESP_RETURN_ON_ERROR(i2c_bus_init_secondary(), TAG, "initialize DAC I2C bus");
    ESP_RETURN_ON_ERROR(reset(), TAG, "reset DAC");
    hp_shutdown_pending = false;

    for (uint8_t address = 0x30; address <= 0x33; ++address) {
        if (i2c_bus_probe_address_secondary(address, 20) != ESP_OK) continue;
        ESP_RETURN_ON_ERROR(i2c_bus_add_device_secondary(address, &device), TAG, "attach DAC");
        const esp_err_t err = identify();
        if (err == ESP_OK) {
            ready = true;
            ESP_LOGI(TAG, "CS43131 at 0x%02X, revision %02X.%02X", address, revision, subrevision);
            return ESP_OK;
        }
        ESP_RETURN_ON_ERROR(i2c_bus_remove_device(&device), TAG, "detach DAC candidate");
        if (err != ESP_ERR_NOT_FOUND) return err;
    }
    ESP_LOGE(TAG, "No CS43131 identified on I2C1 (0x30..0x33)");
    return ESP_ERR_NOT_FOUND;
}

bool cs43131_is_ready() { return ready; }
uint8_t cs43131_get_revision() { return revision; }
uint8_t cs43131_get_subrevision() { return subrevision; }

esp_err_t cs43131_prepare_pcm_playback_32bit(uint32_t rate) { return prepare_pcm(rate, {32, 32}, false); }

esp_err_t cs43131_prepare_lite_playback(uint32_t rate, uint16_t bits_per_sample)
{
    const uint8_t data_bits = bits_per_sample == 16 ? 16 : bits_per_sample == 24 ? 24 : 32;
    return prepare_pcm(rate, {data_bits, 32}, false);
}

esp_err_t cs43131_prepare_lite_pcm(uint32_t rate, PcmOutputFormat format)
{
    if (!pcm_output_format_valid(format)) return ESP_ERR_INVALID_ARG;
    return prepare_pcm(rate, format, true);
}

esp_err_t cs43131_enable_asp_input()
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready || hp_shutdown_pending) return ESP_ERR_INVALID_STATE;
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read ASP power state");
    if (!(power & kDownHp) || (power & kDownCrystal)) return ESP_ERR_INVALID_STATE;
    return cs43131_write_reg(kPower, power & ~kDownAsp);
}

esp_err_t cs43131_read_asp_status(uint8_t *status)
{
    if (status == nullptr) return ESP_ERR_INVALID_ARG;
    if (!cs43131_output_bypassed()) return cs43131_read_reg(kAspStatus, status);
    *status = 0;
    return ESP_OK;
}

esp_err_t cs43131_prepare_headphone_playback(Cs43131OutputProfile)
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready || hp_shutdown_pending) return ESP_ERR_INVALID_STATE;
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read headphone power state");
    if ((power & (kDownHp | kDownAsp)) != kDownHp) return ESP_ERR_INVALID_STATE;

    const RegisterByte muted[] = {
        {kVolumeRight, kStartupVolume}, {kVolumeLeft, kStartupVolume},
        {kPcmPath, cs43131_playback_path_control_1(true)}, {kPcmPolarity, 0},
#if SGL_PLAYER_CS43131_LITE_DEFAULTS
        {kHpDetect, 0xEA},
#endif
    };
    ESP_RETURN_ON_ERROR(write_sequence(muted), TAG, "configure muted PCM");
    ESP_RETURN_ON_ERROR(write_playback_profile(), TAG, "configure headphone output");
    return enable_headphone(power);
}

esp_err_t cs43131_switch_headphone_output_profile(Cs43131OutputProfile)
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready) return ESP_ERR_INVALID_STATE;
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read headphone power state");
    if ((power & kDownHp) && !hp_shutdown_pending) return write_playback_profile();

    RegisterByte previous[] = {{kPcmFilter, 0}, {kClassH, 0}, {kHpOutput, 0}};
    for (RegisterByte &item : previous) {
        ESP_RETURN_ON_ERROR(cs43131_read_reg(item.address, &item.value), TAG, "save headphone profile");
    }
    ESP_RETURN_ON_ERROR(disable_headphone(power), TAG, "settle headphone stage before changing profile");
    esp_err_t err = write_playback_profile();
    if (err == ESP_OK) err = enable_headphone(power);
    if (err == ESP_OK) return ESP_OK;

    // Register writes are legal only with the headphone stage confirmed off.
    uint8_t current_power = 0;
    if (cs43131_read_reg(kPower, &current_power) == ESP_OK &&
        disable_headphone(current_power) == ESP_OK && write_sequence(previous) == ESP_OK) {
        (void)enable_headphone(power);
    }
    return err;
}

esp_err_t cs43131_get_pcm_mute(bool *muted)
{
    if (muted == nullptr) return ESP_ERR_INVALID_ARG;
    uint8_t path = 0;
    const esp_err_t err = cs43131_read_reg(kPcmPath, &path);
    if (err == ESP_OK) *muted = (path & kMutedChannels) != 0;
    return err;
}

esp_err_t cs43131_set_pcm_mute(bool mute)
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready) return ESP_ERR_INVALID_STATE;
    return cs43131_write_reg(kPcmPath, cs43131_playback_path_control_1(mute));
}

esp_err_t cs43131_set_pcm_volume_attenuation(uint8_t amount)
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready) return ESP_ERR_INVALID_STATE;
    uint8_t left = amount, right = amount;
    cs43131_playback_channel_attenuation(amount, &left, &right);
    const RegisterByte volume[] = {{kVolumeRight, right}, {kVolumeLeft, left}};
    return write_sequence(volume);
}

esp_err_t cs43131_power_down_headphone_playback()
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready) return ESP_ERR_INVALID_STATE;
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read power before stop");
    ESP_RETURN_ON_ERROR(disable_headphone(power), TAG, "power down headphone stage");
    return cs43131_write_reg(kPower, power | kDownHp | kDownAsp);
}

esp_err_t cs43131_finish_pcm_playback()
{
    if (cs43131_output_bypassed()) return ESP_OK;
    if (!ready) return ESP_ERR_INVALID_STATE;
    // Also handles a failed startup after the headphone power bit was cleared.
    ESP_RETURN_ON_ERROR(cs43131_power_down_headphone_playback(), TAG, "power down PCM path");
    uint8_t power = 0;
    ESP_RETURN_ON_ERROR(cs43131_read_reg(kPower, &power), TAG, "read power before clock release");
    return stop_clock(power);
}

#include "usb_audio.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>

#include "cs43131.h"
#include "cs43131_playback_settings.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "i2s_output.h"
#include "tusb.h"

namespace {
constexpr char kTag[] = "player_uac";
constexpr uint8_t kStreamInterface = 1;
constexpr uint8_t kInputTerminal = 1;
constexpr uint8_t kVolumeUnit = 2;
constexpr uint8_t kOutputTerminal = 3;
constexpr uint8_t kClock = 4;
constexpr uint32_t kRateLow = 48000;
constexpr uint32_t kRateHigh = 96000;
constexpr int16_t kMinDb = -95 * 256;
constexpr int16_t kStepDb = 128;
constexpr unsigned kFrameBytes = 6;
constexpr unsigned kFramesPerWrite = 192;
constexpr uint32_t kStereo = 3; // Front Left, Front Right
constexpr uint8_t kVolumeControl = (AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_MUTE_POS) |
                                  (AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_VOLUME_POS);
constexpr int kAcLength = TUD_AUDIO20_DESC_CLK_SRC_LEN + TUD_AUDIO20_DESC_INPUT_TERM_LEN +
                          TUD_AUDIO20_DESC_FEATURE_UNIT_LEN(2) + TUD_AUDIO20_DESC_OUTPUT_TERM_LEN;
constexpr int kConfigLength = TUD_CONFIG_DESC_LEN + TUD_AUDIO20_DESC_IAD_LEN + TUD_AUDIO20_DESC_STD_AC_LEN +
    TUD_AUDIO20_DESC_CS_AC_LEN + kAcLength + 2 * TUD_AUDIO20_DESC_STD_AS_LEN +
    TUD_AUDIO20_DESC_CS_AS_INT_LEN + TUD_AUDIO20_DESC_TYPE_I_FORMAT_LEN +
    TUD_AUDIO20_DESC_STD_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_CS_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP_LEN;

// Reserve one extra stereo frame for the asynchronous feedback adjustment.
// The endpoint sends every 1 ms at FS and every 125 us at HS.
#define AUDIO_CONFIG(interval_us_frames, feedback_bytes, feedback_interval) \
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, kConfigLength, 0, 100), \
    TUD_AUDIO20_DESC_IAD(0, 2, 0), \
    TUD_AUDIO20_DESC_STD_AC(0, 0, 0), \
    TUD_AUDIO20_DESC_CS_AC(0x0200, AUDIO20_FUNC_DESKTOP_SPEAKER, kAcLength, 0), \
    TUD_AUDIO20_DESC_CLK_SRC(kClock, AUDIO20_CLOCK_SOURCE_ATT_INT_PRO_CLK, \
                             AUDIO20_CTRL_RW | (AUDIO20_CTRL_R << 2), 0, 0), \
    TUD_AUDIO20_DESC_INPUT_TERM(kInputTerminal, AUDIO_TERM_TYPE_USB_STREAMING, 0, kClock, 2, kStereo, 0, 0, 0), \
    TUD_AUDIO20_DESC_FEATURE_UNIT(kVolumeUnit, kInputTerminal, 0, kVolumeControl, 0, 0), \
    TUD_AUDIO20_DESC_OUTPUT_TERM(kOutputTerminal, AUDIO_TERM_TYPE_OUT_HEADPHONES, 0, kVolumeUnit, kClock, 0, 0), \
    TUD_AUDIO20_DESC_STD_AS_INT(kStreamInterface, 0, 0, 0), \
    TUD_AUDIO20_DESC_STD_AS_INT(kStreamInterface, 1, 2, 0), \
    TUD_AUDIO20_DESC_CS_AS_INT(kInputTerminal, 0, AUDIO20_FORMAT_TYPE_I, AUDIO20_DATA_FORMAT_TYPE_I_PCM, 2, kStereo, 0), \
    TUD_AUDIO20_DESC_TYPE_I_FORMAT(3, 24), \
    TUD_AUDIO20_DESC_STD_AS_ISO_EP(0x01, uint8_t(TUSB_XFER_ISOCHRONOUS) | uint8_t(TUSB_ISO_EP_ATT_ASYNCHRONOUS), \
                                  ((interval_us_frames) + 1) * kFrameBytes, 1), \
    TUD_AUDIO20_DESC_CS_AS_ISO_EP(0, 0, AUDIO20_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0), \
    TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP(0x81, feedback_bytes, feedback_interval)
const uint8_t fs_config[] = { AUDIO_CONFIG(kRateHigh / 1000, 4, 1) };
const uint8_t hs_config[] = { AUDIO_CONFIG(kRateHigh / 8000, 4, 4) };
static_assert(sizeof(fs_config) == kConfigLength && sizeof(hs_config) == kConfigLength);
static_assert((kRateHigh / 1000 + 1) * kFrameBytes <= CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX);
#undef AUDIO_CONFIG

std::atomic<bool> active, link_awake, stop, worker_running, open, host_control{true}, host_muted;
std::atomic<uint32_t> rate{kRateLow}, playing_rate, peaks;
std::atomic<uint8_t> device_volume{50};
std::atomic<int16_t> host_db{-24 * 256};
std::atomic<const char *> stream_error;

void close_dac()
{
    playing_rate.store(0);
    peaks.store(0);
    (void)cs43131_set_pcm_mute(true);
    if (i2s_output_is_started()) {
        (void)i2s_output_stream_write_silence(256, 40);
    }
    const esp_err_t err = cs43131_finish_pcm_playback();
    if (err != ESP_OK) ESP_LOGW(kTag, "CS43131 shutdown failed: %s", esp_err_to_name(err));
    (void)i2s_output_stop();
}

esp_err_t open_dac(uint32_t hz)
{
    esp_err_t err = cs43131_prepare_pcm_playback_32bit(hz);
    if (err == ESP_OK) err = i2s_output_stream_start_32bit(hz);
    if (err == ESP_OK) err = i2s_output_stream_write_silence(256, 80);
    if (err == ESP_OK) err = cs43131_enable_asp_input();
    if (err == ESP_OK) err = i2s_output_stream_write_silence(512, 80);
    if (err == ESP_OK) err = cs43131_prepare_headphone_playback(Cs43131OutputProfile::NormalHeadphones);
    return err;
}

void audio_worker(void *)
{
    uint8_t packed[kFramesPerWrite * kFrameBytes];
    int32_t pcm[kFramesPerWrite * 2];
    uint32_t dac_rate = 0, failed_rate = 0;
    bool priming = true;
    int applied_volume = -1;

    while (!stop.load()) {
        const uint32_t wanted = open.load() && link_awake.load() ? rate.load() : 0;
        if (wanted != dac_rate && wanted != failed_rate) {
            if (dac_rate) close_dac();
            dac_rate = 0;
            failed_rate = 0;
            priming = true;
            applied_volume = -1;
            stream_error.store(nullptr);
            if (wanted) {
                const esp_err_t err = open_dac(wanted);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "CS43131 start at %lu Hz failed: %s", (unsigned long)wanted, esp_err_to_name(err));
                    close_dac();
                    failed_rate = wanted;
                    stream_error.store("DAC stream failed");
                } else dac_rate = wanted;
            }
        }
        if (!wanted) {
            failed_rate = 0;
            stream_error.store(nullptr);
        }
        if (!dac_rate || stop.load()) {
            vTaskDelay(1);
            continue;
        }

        const unsigned available = tud_audio_available() / kFrameBytes;
        const unsigned chunk = dac_rate / 500; // Two milliseconds per I2S write.
        if (priming && available < 2 * chunk) {
            vTaskDelay(1);
            continue;
        }
        priming = false;
        const bool host = host_control.load();
        const auto raw = device_volume.load();
        const bool mute = host ? host_muted.load() : raw == 0;
        const int half_db = host ? std::max<int>(-host_db.load() / kStepDb, cs43131_playback_volume_to_half_db(100)) :
                                   cs43131_playback_volume_to_half_db(raw);
        const int volume = mute ? 256 : half_db;
        if (applied_volume != volume &&
            cs43131_set_pcm_volume_attenuation(static_cast<uint8_t>(half_db)) == ESP_OK &&
            cs43131_set_pcm_mute(mute) == ESP_OK) applied_volume = volume;

        const unsigned frames = tud_audio_read(packed, std::min(available, chunk) * kFrameBytes) / kFrameBytes;
        uint32_t peak[2] = {};
        for (unsigned i = 0; i < 2 * frames; ++i) {
            const uint8_t *sample = packed + 3 * i;
            const uint32_t left_aligned = (uint32_t(sample[0]) << 8) | (uint32_t(sample[1]) << 16) |
                                          (uint32_t(sample[2]) << 24);
            pcm[i] = std::bit_cast<int32_t>(left_aligned);
            const uint32_t magnitude = pcm[i] < 0 ? 0U - left_aligned : left_aligned;
            peak[i % 2] = std::max(peak[i % 2], magnitude);
        }
        if (!frames) {
            if (tud_audio_available() == 0) (void)i2s_output_stream_write_silence(chunk, 40);
            vTaskDelay(1);
            continue;
        }
        if (i2s_output_stream_write_pcm32(pcm, frames, 40) == ESP_OK) {
            playing_rate.store(dac_rate);
            const uint32_t previous = peaks.load();
            const unsigned left = std::max(peak[0] >> 24, (previous & 0xff) * 31 / 32);
            const unsigned right = std::max(peak[1] >> 24, (previous >> 8) * 31 / 32);
            peaks.store(left | (right << 8));
        }
    }
    if (dac_rate) close_dac();
    worker_running.store(false);
    vTaskDelete(nullptr);
}

template <typename T>
bool reply(uint8_t port, const tusb_control_request_t *request, T value)
{
    return tud_audio_buffer_and_schedule_control_xfer(port, request, &value, sizeof(value));
}
} // namespace

tinyusb_audio_config usb_audio_descriptors() { return {fs_config, hs_config}; }

esp_err_t usb_audio_start()
{
    esp_err_t err = cs43131_init();
    if (err != ESP_OK) return err;
    worker_running.store(true);
    if (xTaskCreatePinnedToCore(audio_worker, "sgl_uac_i2s", 4096, nullptr, 7, nullptr, 0) != pdPASS) {
        worker_running.store(false);
        return ESP_ERR_NO_MEM;
    }
    active.store(true);
    return ESP_OK;
}

void usb_audio_connected(bool awake) { link_awake.store(awake && active.load()); }

void usb_audio_detached()
{
    link_awake.store(false);
    open.store(false);
}

void usb_audio_stop()
{
    active.store(false);
    stop.store(true);
    while (worker_running.load()) vTaskDelay(1);
}

void usb_audio_host_volume(bool enabled) { host_control.store(enabled); }
void usb_audio_device_volume(uint8_t volume) { device_volume.store(volume); }

void usb_audio_info(usb_mode_info_t *info)
{
    if (info->mode != USB_DAC) return;
    info->volume_half_db = -(host_control.load() ?
        std::max<int>(-host_db.load() / kStepDb, cs43131_playback_volume_to_half_db(100)) :
        cs43131_playback_volume_to_half_db(device_volume.load()));
    if (link_awake.load() && open.load()) {
        info->sample_rate = playing_rate.load();
        const uint32_t value = peaks.load();
        info->peak_left = value & 0xff;
        info->peak_right = value >> 8;
    }
    if (!info->error) info->error = stream_error.load();
}

extern "C" bool tud_audio_set_itf_cb(uint8_t, const tusb_control_request_t *request)
{
    if (tu_u16_low(request->wIndex) == kStreamInterface) open.store(tu_u16_low(request->wValue) != 0);
    return true;
}

extern "C" void tud_audio_feedback_params_cb(uint8_t, uint8_t, audio_feedback_params_t *params)
{
    params->method = AUDIO_FEEDBACK_METHOD_FIFO_COUNT;
    params->sample_freq = rate.load();
}

extern "C" bool tud_audio_get_req_entity_cb(uint8_t port, const tusb_control_request_t *r)
{
    const uint8_t entity = tu_u16_high(r->wIndex);
    const uint8_t selector = tu_u16_high(r->wValue);
    if (tu_u16_low(r->wValue) != 0) return false;
    if (entity == kClock && selector == AUDIO20_CS_CTRL_SAM_FREQ) {
        if (r->bRequest == AUDIO20_CS_REQ_CUR) return reply(port, r, tu_htole32(rate.load()));
        if (r->bRequest == AUDIO20_CS_REQ_RANGE) {
            const uint8_t limits[] = { 2, 0,
                U32_TO_U8S_LE(kRateLow), U32_TO_U8S_LE(kRateLow), U32_TO_U8S_LE(0),
                U32_TO_U8S_LE(kRateHigh), U32_TO_U8S_LE(kRateHigh), U32_TO_U8S_LE(0) };
            return reply(port, r, std::to_array(limits));
        }
    }
    if (entity == kClock && selector == AUDIO20_CS_CTRL_CLK_VALID && r->bRequest == AUDIO20_CS_REQ_CUR)
        return reply(port, r, uint8_t{1});
    if (entity == kVolumeUnit && selector == AUDIO20_FU_CTRL_MUTE && r->bRequest == AUDIO20_CS_REQ_CUR)
        return reply(port, r, static_cast<uint8_t>(host_muted.load()));
    if (entity == kVolumeUnit && selector == AUDIO20_FU_CTRL_VOLUME) {
        if (r->bRequest == AUDIO20_CS_REQ_CUR) return reply(port, r, tu_htole16(static_cast<uint16_t>(host_db.load())));
        if (r->bRequest == AUDIO20_CS_REQ_RANGE) {
            const uint16_t limits[] = { tu_htole16(1), tu_htole16(static_cast<uint16_t>(kMinDb)), 0, tu_htole16(kStepDb) };
            return reply(port, r, std::to_array(limits));
        }
    }
    return false;
}

extern "C" bool tud_audio_set_req_entity_cb(uint8_t, const tusb_control_request_t *r, uint8_t *data)
{
    if (r->bRequest != AUDIO20_CS_REQ_CUR || tu_u16_low(r->wValue) != 0) return false;
    const uint8_t entity = tu_u16_high(r->wIndex);
    const uint8_t selector = tu_u16_high(r->wValue);
    if (entity == kClock && selector == AUDIO20_CS_CTRL_SAM_FREQ && r->wLength == 4) {
        uint32_t little_endian;
        memcpy(&little_endian, data, sizeof(little_endian));
        const uint32_t hz = tu_le32toh(little_endian);
        if (hz != kRateLow && hz != kRateHigh) return false;
        // Both hosts and TinyUSB configure feedback when selecting the streaming alternate setting.
        if (open.load()) return hz == rate.load();
        rate.store(hz);
        return true;
    }
    if (entity != kVolumeUnit) return false;
    if (selector == AUDIO20_FU_CTRL_MUTE && r->wLength == 1) {
        host_muted.store(data[0] != 0);
        return true;
    }
    if (selector == AUDIO20_FU_CTRL_VOLUME && r->wLength == 2) {
        uint16_t little_endian;
        memcpy(&little_endian, data, sizeof(little_endian));
        const int16_t db = std::bit_cast<int16_t>(tu_le16toh(little_endian));
        host_db.store(std::clamp<int16_t>(db, kMinDb, 0));
        return true;
    }
    return false;
}

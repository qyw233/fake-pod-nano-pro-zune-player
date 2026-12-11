#include "bluetooth_tx_probe.h"

#include <algorithm>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "stack/bt_types.h"

// These Bluedroid entry points are shared by the stock and codec-fork hosts.
extern "C" void __real_bta_av_ci_src_data_ready(uint8_t channel);
extern "C" BT_HDR *__real_btc_a2dp_source_audio_readbuf();
extern "C" uint16_t __real_AVDT_WriteReqOpt(uint8_t handle, BT_HDR *packet, uint32_t timestamp,
                                           uint8_t payload_type, uint8_t options);
extern "C" uint16_t __real_L2CA_FlushChannel(uint16_t channel, uint16_t count);
extern "C" void __real_bta_av_co_audio_drop(uint8_t handle);
extern "C" void __real_hci_host_send_packet(uint8_t *data, uint16_t length);
extern "C" void __real_l2c_link_process_num_completed_pkts(uint8_t *data, uint8_t length);
// Cross-checks the rate decoded from the frames on the air against the
// negotiated stream format held by the audio layer.
extern "C" void bt_audio_report_stream_rate(uint32_t hertz);
extern "C" uint32_t bt_audio_source_codec();

namespace {
constexpr char kTag[] = "sgl_bt_tx";
constexpr uint8_t kAudioChannel = 0x40;
constexpr uint8_t kHciAclPacket = 0x02;
constexpr uint8_t kSbcSyncword = 0x9c;
constexpr int64_t kLogIntervalUs = 1000000;

struct Timing {
    unsigned count = 0;
    unsigned max_gap_us = 0;
    int64_t last_us = 0;

    void record(int64_t now)
    {
        if (last_us != 0) max_gap_us = std::max(max_gap_us, static_cast<unsigned>(now - last_us));
        last_us = now;
        ++count;
    }

    void close_window(int64_t now, int64_t start)
    {
        const auto age = static_cast<unsigned>(now - (last_us != 0 ? last_us : start));
        max_gap_us = std::max(max_gap_us, age);
    }
};

struct Window {
    Timing pcm, media, avdt, acl, completion;
    unsigned pcm_bytes = 0;
    unsigned pcm_missing = 0;
    unsigned pcm_zero = 0;
    unsigned fifo_min = 0;
    unsigned encoded_packets = 0;
    unsigned encoded_empty = 0;
    unsigned sbc_rate = 0;
    unsigned sbc_bitpool = 0;
    unsigned sbc_frame_samples = 0;
    unsigned avdt_samples = 0;
    unsigned avdt_errors = 0;
    unsigned rtp_skip = 0;
    unsigned rtp_rewind = 0;
    unsigned l2cap_peak = 0;
    unsigned stack_drops = 0;
    unsigned acl_completed = 0;
    unsigned avdt_no_rtp = 0;
};

portMUX_TYPE probe_lock = portMUX_INITIALIZER_UNLOCKED;
bool streaming;
Window window;
int64_t window_start_us;
bool rtp_started;
uint32_t rtp_next;

void record_media_tick()
{
    portENTER_CRITICAL(&probe_lock);
    if (streaming) window.media.record(esp_timer_get_time());
    portEXIT_CRITICAL(&probe_lock);
}
} // namespace

void bt_tx_probe_set_streaming(bool enabled)
{
    portENTER_CRITICAL(&probe_lock);
    if (streaming != enabled) {
        streaming = enabled;
        window = {};
        window_start_us = esp_timer_get_time();
        rtp_started = false;
    }
    portEXIT_CRITICAL(&probe_lock);
}

void bt_tx_probe_pcm(const uint8_t *data, size_t supplied, size_t requested, size_t remaining)
{
    const bool zero = supplied != 0 &&
        std::all_of(data, data + supplied, [](uint8_t value) { return value == 0; });
    portENTER_CRITICAL(&probe_lock);
    if (streaming) {
        const auto fill = static_cast<unsigned>(remaining);
        window.fifo_min = window.pcm.count ? std::min(window.fifo_min, fill) : fill;
        window.pcm.record(esp_timer_get_time());
        window.pcm_bytes += supplied;
        window.pcm_missing += requested - supplied;
        if (zero) window.pcm_zero += supplied;
    }
    portEXIT_CRITICAL(&probe_lock);
}

void bt_tx_probe_log()
{
    Window sample;
    int64_t elapsed;
    portENTER_CRITICAL(&probe_lock);
    const int64_t now = esp_timer_get_time();
    elapsed = now - window_start_us;
    if (!streaming || elapsed < kLogIntervalUs) {
        portEXIT_CRITICAL(&probe_lock);
        return;
    }
    sample = window;
    sample.pcm.close_window(now, window_start_us);
    sample.media.close_window(now, window_start_us);
    sample.avdt.close_window(now, window_start_us);
    sample.acl.close_window(now, window_start_us);
    sample.completion.close_window(now, window_start_us);

    // Keep event timestamps across windows so a stall crossing the log boundary counts.
    window = {};
    window.pcm.last_us = sample.pcm.last_us;
    window.media.last_us = sample.media.last_us;
    window.avdt.last_us = sample.avdt.last_us;
    window.acl.last_us = sample.acl.last_us;
    window.completion.last_us = sample.completion.last_us;
    window.sbc_rate = sample.sbc_rate;
    window.sbc_bitpool = sample.sbc_bitpool;
    window.sbc_frame_samples = sample.sbc_frame_samples;
    window_start_us = now;
    portEXIT_CRITICAL(&probe_lock);

    ESP_LOGI(kTag, "pcm %ums reads=%u max_gap_us=%u bytes=%u missing=%u zero=%u fifo_min=%u",
             static_cast<unsigned>(elapsed / 1000), sample.pcm.count, sample.pcm.max_gap_us,
             sample.pcm_bytes, sample.pcm_missing, sample.pcm_zero, sample.fifo_min);
    const uint32_t codec = bt_audio_source_codec();
    const char *codec_name = codec == 2 ? "aptX HD" : (codec == 1 ? "aptX" : "SBC");
    ESP_LOGI(kTag, "media codec=%s no_rtp=%u ticks=%u max_tick_us=%u encoded=%u empty=%u sbc_hz=%u bitpool=%u "
             "avdt=%u max_avdt_us=%u samples=%u rtp_skip=%u rtp_rewind=%u errors=%u "
             "l2cap_peak=%u drops=%u",
             codec_name, sample.avdt_no_rtp,
             sample.media.count, sample.media.max_gap_us, sample.encoded_packets, sample.encoded_empty,
             sample.sbc_rate, sample.sbc_bitpool, sample.avdt.count, sample.avdt.max_gap_us,
             sample.avdt_samples, sample.rtp_skip, sample.rtp_rewind, sample.avdt_errors,
             sample.l2cap_peak, sample.stack_drops);
    ESP_LOGI(kTag, "acl sent=%u max_send_us=%u completed=%u events=%u max_complete_us=%u",
             sample.acl.count, sample.acl.max_gap_us, sample.acl_completed,
             sample.completion.count, sample.completion.max_gap_us);
}

extern "C" void __wrap_bta_av_ci_src_data_ready(uint8_t channel)
{
    if (channel == kAudioChannel) record_media_tick();
    __real_bta_av_ci_src_data_ready(channel);
}

extern "C" BT_HDR *__wrap_btc_a2dp_source_audio_readbuf()
{
    BT_HDR *packet = __real_btc_a2dp_source_audio_readbuf();
    unsigned decoded_rate = 0;
    const bool is_sbc = bt_audio_source_codec() == 0;
    portENTER_CRITICAL(&probe_lock);
    if (streaming) {
        if (packet == nullptr) {
            ++window.encoded_empty;
        } else {
            ++window.encoded_packets;
            const uint8_t *header = packet->data + packet->offset;
            if (is_sbc && packet->len >= 4 && header[0] == kSbcSyncword) {
                constexpr unsigned rates[] = {16000, 32000, 44100, 48000};
                const unsigned blocks = 4U * (((header[1] >> 4) & 3U) + 1U);
                const unsigned subbands = (header[1] & 1U) ? 8U : 4U;
                window.sbc_rate = rates[header[1] >> 6];
                window.sbc_bitpool = header[2];
                window.sbc_frame_samples = blocks * subbands;
                decoded_rate = window.sbc_rate;
            } else if (!is_sbc && packet->len >= 4) {
                // aptX / aptX HD: the payload has no frame header, but one media
                // frame is always 128 stereo samples in this build, so keep the
                // RTP timestamp accounting meaningful.
                window.sbc_rate = 0;
                window.sbc_bitpool = 0;
                window.sbc_frame_samples = 128;
            }
        }
    }
    portEXIT_CRITICAL(&probe_lock);
    // The encoder must run at the negotiated rate; report what is really sent.
    bt_audio_report_stream_rate(decoded_rate);
    return packet;
}

extern "C" uint16_t __wrap_AVDT_WriteReqOpt(uint8_t handle, BT_HDR *packet, uint32_t timestamp,
                                           uint8_t payload_type, uint8_t options)
{
    // Bluedroid can free the packet in WriteReq, so copy the frame count first.
    const unsigned frames = packet ? packet->layer_specific : 0;
    const int64_t now = esp_timer_get_time();
    const uint16_t result = __real_AVDT_WriteReqOpt(handle, packet, timestamp, payload_type, options);
    portENTER_CRITICAL(&probe_lock);
    if (streaming) {
        if (result != 0) {
            ++window.avdt_errors;
        } else {
            window.avdt.record(now);
            if (options & 0x01U) ++window.avdt_no_rtp;
            const unsigned samples = frames * window.sbc_frame_samples;
            window.avdt_samples += samples;
            if (samples != 0) {
                if (rtp_started) {
                    const uint32_t skipped = timestamp - rtp_next;
                    if (skipped < 0x80000000U) window.rtp_skip += skipped;
                    else ++window.rtp_rewind;
                }
                rtp_next = timestamp + samples;
                rtp_started = true;
            }
        }
    }
    portEXIT_CRITICAL(&probe_lock);
    return result;
}

extern "C" uint16_t __wrap_L2CA_FlushChannel(uint16_t channel, uint16_t count)
{
    const uint16_t queued = __real_L2CA_FlushChannel(channel, count);
    // A zero count is Bluedroid's queue-depth query.
    if (count == 0) {
        portENTER_CRITICAL(&probe_lock);
        if (streaming) window.l2cap_peak = std::max(window.l2cap_peak, static_cast<unsigned>(queued));
        portEXIT_CRITICAL(&probe_lock);
    }
    return queued;
}

extern "C" void __wrap_bta_av_co_audio_drop(uint8_t handle)
{
    portENTER_CRITICAL(&probe_lock);
    if (streaming) ++window.stack_drops;
    portEXIT_CRITICAL(&probe_lock);
    __real_bta_av_co_audio_drop(handle);
}

extern "C" void __wrap_hci_host_send_packet(uint8_t *data, uint16_t length)
{
    if (length > 0 && data[0] == kHciAclPacket) {
        portENTER_CRITICAL(&probe_lock);
        if (streaming) window.acl.record(esp_timer_get_time());
        portEXIT_CRITICAL(&probe_lock);
    }
    __real_hci_host_send_packet(data, length);
}

extern "C" void __wrap_l2c_link_process_num_completed_pkts(uint8_t *data, uint8_t length)
{
    // HCI Number Of Completed Packets contains [handle, count] LE16 pairs.
    if (length >= 1 && data[0] <= (length - 1U) / 4U) {
        unsigned completed = 0;
        for (unsigned i = 0; i < data[0]; ++i) {
            const uint8_t *entry = data + 1U + 4U * i;
            completed += entry[2] | (static_cast<unsigned>(entry[3]) << 8);
        }
        if (completed != 0) {
            portENTER_CRITICAL(&probe_lock);
            if (streaming) {
                window.completion.record(esp_timer_get_time());
                window.acl_completed += completed;
            }
            portEXIT_CRITICAL(&probe_lock);
        }
    }
    __real_l2c_link_process_num_completed_pkts(data, length);
}

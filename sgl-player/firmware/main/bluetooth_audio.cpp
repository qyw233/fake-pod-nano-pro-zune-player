#include "bluetooth_audio.h"
#include "bluetooth_tx_probe.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "audio_decode_workspace.h"
#include "audio_service.h"
#include "cs43131.h"
#include "esp_a2dp_api.h"
#include "esp_a2dp_legacy_api.h"
#include "esp_avrc_api.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "i2s_output.h"
#include "local_media.h"

extern "C" esp_err_t __real_i2s_output_stream_start_32bit(uint32_t rate);
extern "C" esp_err_t __real_i2s_output_stream_write_pcm32(const int32_t *, size_t, uint32_t);
extern "C" esp_err_t __real_i2s_output_stream_write_silence(size_t, uint32_t);
extern "C" esp_err_t __real_i2s_output_stop(void);
extern "C" bool __real_i2s_output_is_started(void);
extern "C" uint32_t __real_i2s_output_sample_rate_hz(void);
extern "C" void __real__Z27audio_decode_workspace_trimP20AudioDecodeWorkspacejj(
    AudioDecodeWorkspace *, size_t, size_t);

namespace {
constexpr char kName[] = "SGL Player";
constexpr char kTag[] = "sgl_bt";
// PSRAM stream buffers: 64 KB TX (~227 ms at 48k/24-bit aptX HD), 96 KB RX (~167 ms at 96k/24-bit LDAC).
constexpr size_t kPcmSize = 65536;
#if CONFIG_BT_A2DP_LDAC_DECODER || CONFIG_BT_A2DP_APTX_DECODER || CONFIG_BT_A2DP_AAC_DECODER
constexpr size_t kReceivePcmSize = 98304;
#else
constexpr size_t kReceivePcmSize = kPcmSize;
#endif
constexpr size_t kArtLimit = 192 * 1024;
constexpr int64_t kArtRetryUs = 1200000;
constexpr int64_t kArtIdleRetryUs = 9000000;
constexpr int64_t kArtTimeoutUs = 6000000;
constexpr uint32_t kSourceRate = 44100;

enum class Action : uint8_t { Connect, Remote, Scan, Volume };
struct Command { Action type; uint8_t value; esp_bd_addr_t address; };
struct SinkFormat {
    uint32_t rate : 18;
    uint32_t sample_bytes : 3;
    uint32_t mono : 1;
    uint32_t reserved : 10;

    unsigned frame_bytes() const { return sample_bytes * (mono ? 1 : 2); }
};
static_assert(sizeof(SinkFormat) == sizeof(uint32_t));

std::atomic<int> desired{BT_AUDIO_OFF};
std::atomic<int> active{BT_AUDIO_OFF};
std::atomic<int> streaming{BT_AUDIO_OFF};
std::atomic<bool> bt_tx_virtual_hw{false};
std::atomic<int> volume{50};
std::atomic<uint32_t> source_gain_q24{2112029U}; // Q24 at the default -18 dB.
std::atomic<bool> peer_abs_volume{false};
std::atomic<SinkFormat> sink_format{SinkFormat{}};
StaticSemaphore_t sink_mutex_buf;
SemaphoreHandle_t sink_mutex;
std::atomic<bool> sink_flush_pending{true};
std::atomic<uint8_t> transaction{0};
std::atomic<uint32_t> cover_id{0};
std::atomic<bool> transitioning{false};
std::atomic<bool> release_local_workspace{false};
std::atomic<bool> pause_source{false};
std::atomic<uint32_t> source_flush_gen{1};
uint32_t source_prod_gen = 0;
uint32_t source_cons_gen = 0;
portMUX_TYPE info_lock = portMUX_INITIALIZER_UNLOCKED;
bt_audio_info_t snapshot = {};
esp_bd_addr_t peers[BT_AUDIO_MAX_PEERS];
esp_bd_addr_t connected_peer;
bool peer_connected;
bool controller_up;
bool host_up;
bool profile_up;
bool avrc_up;
/* 真正被 init 起来的那个 profile。拆栈必须按它来选 sink/source 的 deinit，
 * 不能按调用者传进来的 role：失败路径里传的是目标角色，拿它去 deinit 会拆错，
 * 结果 A2DP 半边残留、AVDTP 的 PSM 注册不上，手机连上来就是 unknown PSM: 25。 */
int profile_role = BT_AUDIO_OFF;
bool discovery;
uint32_t line_rate;
int applied_volume = -1;
// Sink underrun smoothing and clock-drift compensation state (owned by bt_task).
int32_t sink_last_l = 0;
int32_t sink_last_r = 0;
bool sink_was_underrun = true;
int32_t sink_fill_ema = 0;
uint32_t sink_drift_frames = 0;
TaskHandle_t worker;
QueueHandle_t actions;
StreamBufferHandle_t sink_fifo;
StreamBufferHandle_t source_fifo;
StaticStreamBuffer_t sink_buffer;
StaticStreamBuffer_t source_buffer;
// These are kept until reboot so audio and stack callbacks never race a free.
uint8_t *sink_storage;
uint8_t *source_storage;
struct SinkScratch {
    uint8_t pcm[768];
    // +1 extra stereo frame headroom for clock-drift frame insertion.
    int32_t output[768 + 2];
};
SinkScratch *sink_scratch;
uint32_t source_rate = kSourceRate;
// Resampler state in 24-bit domain: Q32 fractional phase + 4-sample history + 2 cascaded 2:1 half-band anti-aliasing filters.
uint64_t phase_q32 = 0;
int32_t resample_hist_l[4];
int32_t resample_hist_r[4];
bool resample_primed;
uint32_t dither_rng = 0x9E3779B9U;

struct HalfBand2x {
    // Doubled 16-entry circular buffer so the 15-tap FIR always reads a contiguous
    // slice hist[pos + 1 .. pos + 15] with zero memmove and zero modulo inside the FIR.
    int32_t hist_l[32];
    int32_t hist_r[32];
    uint32_t pos;
    bool primed;
    bool odd;

    void reset()
    {
        pos = 0;
        primed = false;
        odd = false;
    }

    // 15-tap linear-phase half-band low-pass FIR (Q15, exact unity DC gain, ~55 dB stopband).
    // Even non-zero taps are 0, so only 4 symmetric multiply pairs + center shift per output sample.
    __attribute__((always_inline)) inline bool push(int32_t in_l, int32_t in_r, int32_t &out_l, int32_t &out_r)
    {
        if (__builtin_expect(!primed, 0)) {
            for (int i = 0; i < 32; ++i) {
                hist_l[i] = in_l;
                hist_r[i] = in_r;
            }
            pos = 0;
            primed = true;
            odd = false;
        } else {
            const uint32_t p = pos;
            hist_l[p] = in_l;
            hist_l[p + 16U] = in_l;
            hist_r[p] = in_r;
            hist_r[p + 16U] = in_r;
            pos = (p + 1U) & 15U;
        }
        odd = !odd;
        if (!odd) return false;
        const int32_t *hl = &hist_l[pos];
        const int32_t *hr = &hist_r[pos];
        const int64_t acc_l = (static_cast<int64_t>(hl[8]) << 14)
            + static_cast<int64_t>(hl[7] + hl[9]) * 10205LL
            - static_cast<int64_t>(hl[5] + hl[11]) * 2669LL
            + static_cast<int64_t>(hl[3] + hl[13]) * 746LL
            - static_cast<int64_t>(hl[1] + hl[15]) * 90LL;
        const int64_t acc_r = (static_cast<int64_t>(hr[8]) << 14)
            + static_cast<int64_t>(hr[7] + hr[9]) * 10205LL
            - static_cast<int64_t>(hr[5] + hr[11]) * 2669LL
            + static_cast<int64_t>(hr[3] + hr[13]) * 746LL
            - static_cast<int64_t>(hr[1] + hr[15]) * 90LL;
        out_l = static_cast<int32_t>((acc_l + 16384LL) >> 15);
        out_r = static_cast<int32_t>((acc_r + 16384LL) >> 15);
        return true;
    }
};
HalfBand2x hb_stage[2];
// Single-producer TX packing buffer (128 stereo 24-bit frames = 1 aptX block, or 192 stereo 16-bit frames).
alignas(4) uint8_t source_out_buf[768];

static inline void reset_source_dsp()
{
    phase_q32 = 0;
    resample_primed = false;
    hb_stage[0].reset();
    hb_stage[1].reset();
}

// Catmull-Rom cubic interpolation between hist[1] and hist[2] in 24-bit domain; frac is Q16 in [0, 65536).
static inline int32_t cubic_sample(int32_t y0, int32_t y1, int32_t y2, int32_t y3, int32_t frac)
{
    const int64_t t = frac;
    int64_t v = static_cast<int64_t>(-y0 + 3 * y1 - 3 * y2 + y3);
    v = (v * t) >> 16;
    v += static_cast<int64_t>(2 * y0 - 5 * y1 + 4 * y2 - y3);
    v = (v * t) >> 16;
    v += static_cast<int64_t>(y2 - y0);
    v = (v * t) >> 16;
    v += 2LL * y1;
    return static_cast<int32_t>(v >> 1);
}

static inline int32_t clamp24(int64_t v)
{
    return static_cast<int32_t>(v < -8388608LL ? -8388608LL : (v > 8388607LL ? 8388607LL : v));
}

static inline int16_t clamp16(int32_t v)
{
    return static_cast<int16_t>(v < -32768 ? -32768 : (v > 32767 ? 32767 : v));
}

static inline int32_t tpdf_dither8()
{
    uint32_t x = dither_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    dither_rng = x;
    return static_cast<int32_t>(x & 0xFFU) - static_cast<int32_t>((x >> 8) & 0xFFU);
}
// The negotiated stream format lives in one word so a reader can never observe a
// half-updated mix of codec, channels and rate:
//   [31:8] rate in Hz, [7:4] channels, [3:0] codec
enum : uint32_t { kCodecSbc = 0, kCodecAptx = 1, kCodecAptxHd = 2 };

constexpr uint32_t stream_format_pack(uint8_t codec, uint8_t channels, uint32_t rate)
{
    return (rate << 8) | (uint32_t(channels) << 4) | codec;
}
constexpr uint32_t stream_format_rate(uint32_t format) { return format >> 8; }
constexpr uint8_t stream_format_codec(uint32_t format) { return static_cast<uint8_t>(format & 0xFU); }
inline const char *stream_codec_name(uint8_t codec)
{
    switch (codec) {
    case kCodecAptxHd: return "aptX HD";
    case kCodecAptx: return "aptX";
    default: return "SBC";
    }
}

// The A2DP source stream format is picked by the remote sink, not by the decoder.
// Every consumer (resampler, media feeding, encoder) derives from this one word.
std::atomic<uint32_t> stream_format{stream_format_pack(kCodecSbc, 2, kSourceRate)};
// If what reaches the air disagrees with the word above, the sink starves and
// drops out every couple of seconds. Count it instead of leaving it to the ear.
std::atomic<uint32_t> stream_rate_mismatch{0};
// Link health: a stalled send or an empty FIFO is audible, so both are counted.
std::atomic<uint32_t> tx_stalled{0};
std::atomic<uint32_t> tx_underrun{0};
std::atomic<uint32_t> tx_frames{0};
int64_t last_tx_log;
uint32_t last_tx_frames;
uint8_t cover_handle[ESP_AVRC_CA_IMAGE_HANDLE_LEN];
uint8_t *art_bytes;
size_t art_used;
bool art_available;
bool art_linked;
bool art_receiving;
bool art_discard;
uint32_t art_request;
uint32_t art_pending = UINT32_MAX;
uint32_t art_delivered = UINT32_MAX;
int64_t art_last_data_us;
int64_t art_next_connect_us;
int64_t art_next_metadata_us;
int64_t art_next_image_us;
unsigned art_attempts;
unsigned art_meta_attempts;

void next_artwork()
{
    cover_id.fetch_add(1);
    cover_handle[0] = 0;
    art_pending = UINT32_MAX;
    art_attempts = art_meta_attempts = 0;
    art_next_metadata_us = art_next_image_us = 0;
}

void reset_artwork()
{
    art_available = art_linked = art_receiving = false;
    art_next_connect_us = 0;
    art_delivered = UINT32_MAX;
    next_artwork();
    heap_caps_free(art_bytes);
    art_bytes = nullptr;
    art_used = 0;
}

uint8_t tl() { return transaction.fetch_add(1, std::memory_order_relaxed) & 15; }
void discard_sink_audio()
{
    sink_flush_pending.store(true, std::memory_order_release);
}

/* 把"协商结果"整体作废：格式、帧长、冲洗标记、采样率。只在断链和拆栈时调用。
 * 单纯的流暂停不能走这里——手机恢复播放时不会再发一次 AUDIO_CFG，
 * 清掉格式就等于把自己弄哑。 */
void reset_sink_audio()
{
    sink_format.store(SinkFormat{}, std::memory_order_release);
    sink_flush_pending.store(true, std::memory_order_release);
}

uint8_t attenuation(int percent)
{
    // Match AudioService's half-decibel steps at each 5% UI volume setting.
    static constexpr uint8_t steps[] = {
        200, 96, 84, 75, 66, 59, 52, 48, 44, 40, 36,
        32, 28, 24, 20, 17, 14, 11, 8, 4, 0
    };
    if (percent <= 1) return percent ? 108 : 200;
    if (percent >= 100) return 0;
    if (percent < 5) return 108 - 3 * (percent - 1);
    const int index = percent / 5;
    return steps[index] - ((steps[index] - steps[index + 1]) * (percent % 5) + 2) / 5;
}

void state(int value)
{
    portENTER_CRITICAL(&info_lock);
    if (snapshot.state != value) {
        snapshot.state = value;
        ++snapshot.revision;
    }
    portEXIT_CRITICAL(&info_lock);
}

void reset_info(int role)
{
    portENTER_CRITICAL(&info_lock);
    const uint32_t revision = snapshot.revision + 1;
    snapshot = {};
    snapshot.revision = revision;
    snapshot.mode = role;
    snapshot.state = role == BT_AUDIO_OFF ? BT_AUDIO_IDLE : BT_AUDIO_STARTING;
    peer_connected = false;
    discovery = false;
    portEXIT_CRITICAL(&info_lock);
}

void request_artwork()
{
    const int64_t now = esp_timer_get_time();
    if (!art_linked || !cover_handle[0] || art_receiving || art_pending != UINT32_MAX ||
        art_delivered == cover_id.load() || art_attempts >= 3 || now < art_next_image_us) return;
    static uint8_t descriptor[] =
        "<image-descriptor version=\"1.0\"><image encoding=\"JPEG\" pixel=\"200*200\"/></image-descriptor>";
    const esp_err_t err = art_attempts == 0 ?
        esp_avrc_ct_cover_art_get_linked_thumbnail(cover_handle) :
        esp_avrc_ct_cover_art_get_image(cover_handle, descriptor, sizeof(descriptor) - 1);
    art_next_image_us = now + kArtRetryUs;
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "Cover request: %s", esp_err_to_name(err));
        return;
    }
    ++art_attempts;
    art_receiving = true;
    art_discard = false;
    art_request = cover_id.load();
    art_used = 0;
    art_last_data_us = now;
}

void service_artwork()
{
    if (!art_available) return;
    const int64_t now = esp_timer_get_time();
    if (art_pending != UINT32_MAX) {
        const auto result = local_media_remote_cover_result(art_pending);
        if (result == RemoteCoverResult::Pending) return;
        if (result == RemoteCoverResult::Ready) art_delivered = art_pending;
        art_pending = UINT32_MAX;
    }
    if (art_receiving) {
        if (now - art_last_data_us >= kArtTimeoutUs) {
            // Close the stalled transfer before requesting another image on this channel.
            esp_avrc_ct_cover_art_disconnect();
            art_last_data_us = now;
        }
        return;
    }
    if (art_linked) {
        if (cover_handle[0]) {
            request_artwork();
        } else if (art_delivered != cover_id.load() && now >= art_next_metadata_us) {
            const esp_err_t err = esp_avrc_ct_send_metadata_cmd(tl(), ESP_AVRC_MD_ATTR_COVER_ART);
            const bool retry_soon = err != ESP_OK || art_meta_attempts < 3;
            if (err == ESP_OK && art_meta_attempts < 3) ++art_meta_attempts;
            art_next_metadata_us = now + (retry_soon ? kArtRetryUs : kArtIdleRetryUs);
        }
    } else if (now >= art_next_connect_us) {
        const esp_err_t err = esp_avrc_ct_cover_art_connect(ESP_AVRC_CA_MTU_MAX);
        art_next_connect_us = now + kArtTimeoutUs;
        if (err != ESP_OK) ESP_LOGW(kTag, "Cover connect: %s", esp_err_to_name(err));
    }
}

void request_metadata()
{
    const uint8_t mask = ESP_AVRC_MD_ATTR_TITLE | ESP_AVRC_MD_ATTR_ARTIST | ESP_AVRC_MD_ATTR_PLAYING_TIME;
    esp_avrc_ct_send_metadata_cmd(tl(), mask);
}

void copy_metadata(char *dest, size_t size, const uint8_t *data, int length)
{
    size_t bytes = std::min(size - 1, static_cast<size_t>(length));
    while (bytes > 0 && bytes < static_cast<size_t>(length) && (data[bytes] & 0xC0) == 0x80) --bytes;
    memcpy(dest, data, bytes);
    dest[bytes] = 0;
}

bool update_time(uint32_t position, uint32_t duration, bool playing)
{
    portENTER_CRITICAL(&info_lock);
    const bool started = playing && !snapshot.remote_playing;
    if (position != UINT32_MAX && snapshot.position_ms / 1000 != position / 1000) {
        snapshot.position_ms = position;
        ++snapshot.revision;
    }
    if (duration != UINT32_MAX && snapshot.duration_ms != duration) {
        snapshot.duration_ms = duration;
        ++snapshot.revision;
    }
    if (snapshot.remote_playing != playing) {
        snapshot.remote_playing = playing;
        ++snapshot.revision;
    }
    portEXIT_CRITICAL(&info_lock);
    return started;
}

void refresh_artwork_on_play(bool started)
{
    if (started) {
        request_metadata();
        art_meta_attempts = 0;
        art_next_metadata_us = 0;
        if (art_delivered != cover_id.load() && !art_receiving) {
            art_attempts = 0;
            art_next_image_us = 0;
        }
    }
    service_artwork();
}

void avrc_event(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *param)
{
    if (active.load() == BT_AUDIO_OFF) return;
    switch (event) {
    case ESP_AVRC_CT_CONNECTION_STATE_EVT:
        portENTER_CRITICAL(&info_lock);
        snapshot.remote_controls = param->conn_stat.connected;
        ++snapshot.revision;
        portEXIT_CRITICAL(&info_lock);
        if (param->conn_stat.connected) {
            if (active.load() == BT_AUDIO_RECEIVE) {
                esp_avrc_ct_send_get_rn_capabilities_cmd(tl());
                request_metadata();
                service_artwork();
            } else if (active.load() == BT_AUDIO_SEND) {
                peer_abs_volume.store(false, std::memory_order_release);
                esp_avrc_ct_send_get_rn_capabilities_cmd(tl());
            }
        } else {
            peer_abs_volume.store(false, std::memory_order_release);
            reset_artwork();
        }
        break;
    case ESP_AVRC_CT_REMOTE_FEATURES_EVT:
        if (active.load() == BT_AUDIO_RECEIVE) {
            art_available = (param->rmt_feats.tg_feat_flag & ESP_AVRC_FEAT_FLAG_TG_COVER_ART) != 0;
            ESP_LOGI(kTag, "AVRCP TG features: 0x%04x, cover art %s",
                     (unsigned)param->rmt_feats.tg_feat_flag, art_available ? "available" : "unavailable");
            service_artwork();
        }
        break;
    case ESP_AVRC_CT_GET_RN_CAPABILITIES_RSP_EVT:
        if (active.load() == BT_AUDIO_SEND) {
            if (esp_avrc_rn_evt_bit_mask_operation(
                    ESP_AVRC_BIT_MASK_OP_TEST, &param->get_rn_caps_rsp.evt_set, ESP_AVRC_RN_VOLUME_CHANGE)) {
                esp_avrc_ct_send_register_notification_cmd(tl(), ESP_AVRC_RN_VOLUME_CHANGE, 0);
                const uint8_t abs_vol = static_cast<uint8_t>((volume.load() * 127 + 50) / 100);
                esp_avrc_ct_send_set_absolute_volume_cmd(tl(), abs_vol);
            }
            break;
        }
        for (auto id : {ESP_AVRC_RN_TRACK_CHANGE, ESP_AVRC_RN_PLAY_STATUS_CHANGE}) {
            if (esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_TEST, &param->get_rn_caps_rsp.evt_set, id)) {
                esp_avrc_ct_send_register_notification_cmd(tl(), id, 0);
            }
        }
        if (active.load() == BT_AUDIO_RECEIVE) service_artwork();
        break;
    case ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT:
        if (active.load() == BT_AUDIO_SEND) {
            if (!peer_abs_volume.exchange(true, std::memory_order_acq_rel)) {
                ESP_LOGI(kTag, "AVRCP absolute volume active (0 dBFS TX, peer vol=%u/127)",
                         unsigned(param->set_volume_rsp.volume));
            }
        }
        break;
    case ESP_AVRC_CT_CHANGE_NOTIFY_EVT:
        if (param->change_ntf.event_id == ESP_AVRC_RN_VOLUME_CHANGE && active.load() == BT_AUDIO_SEND) {
            esp_avrc_ct_send_register_notification_cmd(tl(), ESP_AVRC_RN_VOLUME_CHANGE, 0);
        } else if (param->change_ntf.event_id == ESP_AVRC_RN_TRACK_CHANGE) {
            next_artwork();
            portENTER_CRITICAL(&info_lock);
            snapshot.position_ms = 0;
            snapshot.duration_ms = 0;
            snapshot.title[0] = snapshot.artist[0] = 0;
            ++snapshot.revision;
            portEXIT_CRITICAL(&info_lock);
            request_metadata();
            service_artwork();
            esp_avrc_ct_send_register_notification_cmd(tl(), ESP_AVRC_RN_TRACK_CHANGE, 0);
        } else if (param->change_ntf.event_id == ESP_AVRC_RN_PLAY_STATUS_CHANGE) {
            const bool started = update_time(UINT32_MAX, UINT32_MAX,
                                             param->change_ntf.event_parameter.playback == ESP_AVRC_PLAYBACK_PLAYING);
            if (active.load() == BT_AUDIO_RECEIVE) refresh_artwork_on_play(started);
            esp_avrc_ct_send_register_notification_cmd(tl(), ESP_AVRC_RN_PLAY_STATUS_CHANGE, 0);
        }
        break;
    case ESP_AVRC_CT_PLAY_STATUS_RSP_EVT: {
        const bool started = update_time(param->play_status_rsp.song_position, param->play_status_rsp.song_length,
                                         param->play_status_rsp.play_status == ESP_AVRC_PLAYBACK_PLAYING);
        if (active.load() == BT_AUDIO_RECEIVE) refresh_artwork_on_play(started);
        break;
    }
    case ESP_AVRC_CT_METADATA_RSP_EVT:
        if (active.load() != BT_AUDIO_RECEIVE || !param->meta_rsp.attr_text || param->meta_rsp.attr_length <= 0) break;
        if (param->meta_rsp.attr_id == ESP_AVRC_MD_ATTR_COVER_ART) {
            if (!art_linked || param->meta_rsp.attr_length < int(sizeof(cover_handle))) break;
            const auto *handle = param->meta_rsp.attr_text;
            if (!std::all_of(handle, handle + sizeof(cover_handle), [](uint8_t c) { return c >= '0' && c <= '9'; })) break;
            if (cover_handle[0] && memcmp(cover_handle, handle, sizeof(cover_handle)) != 0) next_artwork();
            memcpy(cover_handle, handle, sizeof(cover_handle));
            request_artwork();
        } else {
            portENTER_CRITICAL(&info_lock);
            if (param->meta_rsp.attr_id == ESP_AVRC_MD_ATTR_TITLE) {
                copy_metadata(snapshot.title, sizeof(snapshot.title), param->meta_rsp.attr_text, param->meta_rsp.attr_length);
            } else if (param->meta_rsp.attr_id == ESP_AVRC_MD_ATTR_ARTIST) {
                copy_metadata(snapshot.artist, sizeof(snapshot.artist), param->meta_rsp.attr_text, param->meta_rsp.attr_length);
            }
            ++snapshot.revision;
            portEXIT_CRITICAL(&info_lock);
        }
        break;
    case ESP_AVRC_CT_COVER_ART_STATE_EVT:
        art_linked = param->cover_art_state.state == ESP_AVRC_COVER_ART_CONNECTED;
        ESP_LOGI(kTag, "AVRCP cover channel: %s, reason %u",
                 art_linked ? "connected" : "disconnected", (unsigned)param->cover_art_state.reason);
        if (art_linked) {
            art_meta_attempts = 0;
            art_next_metadata_us = 0;
            service_artwork();
        } else {
            art_receiving = false;
            cover_handle[0] = 0;
            art_next_connect_us = esp_timer_get_time() + kArtRetryUs;
            heap_caps_free(art_bytes);
            art_bytes = nullptr;
            art_used = 0;
        }
        break;
    case ESP_AVRC_CT_COVER_ART_DATA_EVT: {
        if (!art_receiving) break;
        const auto &data = param->cover_art_data;
        art_last_data_us = esp_timer_get_time();
        if (!art_bytes && !art_discard) {
            art_bytes = static_cast<uint8_t *>(heap_caps_malloc(kArtLimit, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (!art_bytes) art_discard = true;
        }
        if (data.status != ESP_BT_STATUS_SUCCESS || data.data_len > kArtLimit - art_used || art_request != cover_id.load()) {
            art_discard = true;
        }
        if (!art_discard && data.data_len && data.p_data) {
            memcpy(art_bytes + art_used, data.p_data, data.data_len);
            art_used += data.data_len;
        }
        if (data.final || data.status != ESP_BT_STATUS_SUCCESS) {
            art_receiving = false;
            const bool jpeg = art_used >= 3 && art_bytes[0] == 0xff && art_bytes[1] == 0xd8 && art_bytes[2] == 0xff;
            if (!art_discard && jpeg && local_media_remote_cover(art_request, art_bytes, art_used)) {
                ESP_LOGI(kTag, "AVRCP cover queued: %u bytes", (unsigned)art_used);
                art_pending = art_request;
                art_bytes = nullptr;
            } else if (art_request == cover_id.load()) {
                ESP_LOGW(kTag, "AVRCP cover unavailable: status %u, %u bytes", (unsigned)data.status, (unsigned)art_used);
            }
            heap_caps_free(art_bytes);
            art_bytes = nullptr;
            art_used = 0;
            if (art_request != cover_id.load()) request_artwork();
        }
        break;
    }
    default: break;
    }
}

void add_peer(const esp_bt_gap_cb_param_t *param)
{
    char name[52] = {};
    uint32_t cod = 0;
    for (int i = 0; i < param->disc_res.num_prop; ++i) {
        const auto &prop = param->disc_res.prop[i];
        if (prop.type == ESP_BT_GAP_DEV_PROP_COD && prop.val && prop.len == sizeof(cod)) {
            memcpy(&cod, prop.val, sizeof(cod));
        } else if (prop.type == ESP_BT_GAP_DEV_PROP_BDNAME && prop.val && prop.len > 0) {
            copy_metadata(name, sizeof(name), static_cast<uint8_t *>(prop.val), prop.len);
        } else if (prop.type == ESP_BT_GAP_DEV_PROP_EIR && prop.val && prop.len > 0 && !name[0]) {
            uint8_t eir[ESP_BT_GAP_EIR_DATA_LEN] = {};
            memcpy(eir, prop.val, std::min<size_t>(prop.len, sizeof(eir)));
            uint8_t len = 0;
            auto *item = esp_bt_gap_resolve_eir_data(eir, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &len);
            if (!item) item = esp_bt_gap_resolve_eir_data(eir, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &len);
            if (item && len) copy_metadata(name, sizeof(name), item, len);
        }
    }
    const uint32_t major = esp_bt_gap_get_cod_major_dev(cod);
    const bool audio_device = major == ESP_BT_COD_MAJOR_DEV_AV ||
        (esp_bt_gap_get_cod_srvc(cod) & ESP_BT_COD_SRVC_RENDERING);
    if (cod && !audio_device && major != ESP_BT_COD_MAJOR_DEV_MISC &&
        major != ESP_BT_COD_MAJOR_DEV_UNCATEGORIZED) return;
    if (!name[0] && audio_device) {
        const auto *address = param->disc_res.bda;
        snprintf(name, sizeof(name), "Audio %02X:%02X:%02X", address[3], address[4], address[5]);
    }
    if (!name[0]) return;
    portENTER_CRITICAL(&info_lock);
    int index = 0;
    while (index < snapshot.peer_count && memcmp(peers[index], param->disc_res.bda, ESP_BD_ADDR_LEN) != 0) ++index;
    if (index < BT_AUDIO_MAX_PEERS) {
        if (index == snapshot.peer_count) ++snapshot.peer_count;
        memcpy(peers[index], param->disc_res.bda, ESP_BD_ADDR_LEN);
        if (strcmp(snapshot.peers[index], name) != 0) {
            strcpy(snapshot.peers[index], name);
            ++snapshot.revision;
        }
    }
    portEXIT_CRITICAL(&info_lock);
}

void gap_event(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
    const int role = active.load();
    if (role == BT_AUDIO_OFF) return;
    if (event == ESP_BT_GAP_DISC_RES_EVT && role == BT_AUDIO_SEND) add_peer(param);
    else if (event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT) {
        portENTER_CRITICAL(&info_lock);
        discovery = param->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED;
        portEXIT_CRITICAL(&info_lock);
    } else if (event == ESP_BT_GAP_CFM_REQ_EVT) {
        esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, desired.load() == role);
    } else if (event == ESP_BT_GAP_READ_REMOTE_NAME_EVT && param->read_rmt_name.stat == ESP_BT_STATUS_SUCCESS) {
        const auto &remote = param->read_rmt_name;
        const size_t length = strnlen(reinterpret_cast<const char *>(remote.rmt_name), sizeof(remote.rmt_name));
        portENTER_CRITICAL(&info_lock);
        if (peer_connected && memcmp(connected_peer, remote.bda, ESP_BD_ADDR_LEN) == 0) {
            copy_metadata(snapshot.device, sizeof(snapshot.device), remote.rmt_name, length);
            ++snapshot.revision;
        }
        portEXIT_CRITICAL(&info_lock);
    } else if (event == ESP_BT_GAP_PIN_REQ_EVT) {
        esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
        const bool accept = !param->pin_req.min_16_digit && desired.load() == role;
        esp_bt_gap_pin_reply(param->pin_req.bda, accept, accept ? 4 : 0, pin);
    }
}

void configure_sink(const esp_a2d_mcc_t &config)
{
    SinkFormat format = {};
    int codec = BT_CODEC_UNKNOWN;
    if (config.type == ESP_A2D_MCT_SBC) {
        const auto &sbc = config.cie.sbc_info;
        format.rate = (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_48K) ? 48000 :
                      (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_32K) ? 32000 :
                      (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_16K) ? 16000 : 44100;
        format.sample_bytes = 2;
        format.mono = sbc.ch_mode == ESP_A2D_SBC_CIE_CH_MODE_MONO;
        codec = BT_CODEC_SBC;
    }
#if CONFIG_BT_A2DP_AAC_DECODER
    if (config.type == ESP_A2D_MCT_M24) {
        const auto &aac = config.cie.m24_info;
        const unsigned frequency = (unsigned(aac.samp_freq1) << 4) | aac.samp_freq2;
        static constexpr unsigned rates[] = {96000, 88200, 64000, 48000, 44100, 32000,
                                            24000, 22050, 16000, 12000, 11025, 8000};
        for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
            if (frequency == (1U << i)) format.rate = rates[i];
        }
        codec = BT_CODEC_AAC;
        format.sample_bytes = 2;
        format.mono = aac.ch == ESP_A2D_M24_CIE_CH_1;
    }
#endif
#if CONFIG_BT_A2DP_LDAC_DECODER || CONFIG_BT_A2DP_APTX_DECODER
    if (config.type == ESP_A2D_MCT_NON_A2DP) {
        const uint8_t *cie = config.cie.vendor_info;
        const uint32_t vendor = uint32_t(cie[0]) | uint32_t(cie[1]) << 8 |
                                uint32_t(cie[2]) << 16 | uint32_t(cie[3]) << 24;
        const uint16_t id = uint16_t(cie[4]) | uint16_t(cie[5]) << 8;
#if CONFIG_BT_A2DP_LDAC_DECODER
        if (vendor == 0x12d && id == 0xaa) {
            codec = BT_CODEC_LDAC;
            format.sample_bytes = 3;  // Packed little-endian PCM from the LDAC decoder.
            format.mono = (cie[7] & 0x07) == 0x04;
            switch (cie[6] & 0x3f) {
            case 0x20: format.rate = 44100; break;
            case 0x10: format.rate = 48000; break;
            case 0x08: format.rate = 88200; break;
            case 0x04: format.rate = 96000; break;
            default: break;
            }
        }
#endif
#if CONFIG_BT_A2DP_APTX_DECODER
        if (vendor == 0x4f && id == 1) codec = BT_CODEC_APTX;
        if (vendor == 0xd7 && id == 0x24) codec = BT_CODEC_APTX_HD;
        if (vendor == 0x0a && id == 2) codec = BT_CODEC_APTX_LL;
        if (codec == BT_CODEC_APTX || codec == BT_CODEC_APTX_HD || codec == BT_CODEC_APTX_LL) {
            format.sample_bytes = 4;  // The aptX decoder emits left-aligned 24-bit samples.
            format.rate = (cie[6] & 0x30) == 0x20 ? 44100 :
                          (cie[6] & 0x30) == 0x10 ? 48000 : 0;
        }
#endif
    }
#endif
    sink_format.store(format, std::memory_order_release);
    sink_flush_pending.store(true, std::memory_order_release);
    portENTER_CRITICAL(&info_lock);
    snapshot.codec = codec;
    snapshot.sample_rate = format.rate;
    ++snapshot.revision;
    portEXIT_CRITICAL(&info_lock);
    ESP_LOGI(kTag, "A2DP RX codec %d, %lu Hz, %u-byte PCM", codec,
             (unsigned long)format.rate, (unsigned)format.sample_bytes);
}

void configure_source(const esp_a2d_mcc_t &config)
{
    uint32_t rate = 0;
    uint8_t codec = kCodecSbc;
    if (config.type == ESP_A2D_MCT_SBC) {
        const auto &sbc = config.cie.sbc_info;
        rate = (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_48K) ? 48000 :
               (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_32K) ? 32000 :
               (sbc.samp_freq & ESP_A2D_SBC_CIE_SF_16K) ? 16000 : 44100;
    } else if (config.type == ESP_A2D_MCT_NON_A2DP) {
        // Vendor codec: the codec-specific block starts at vendor_info[0] and
        // carries a little-endian 32-bit vendor ID followed by a 16-bit codec ID.
        const uint8_t *v = config.cie.vendor_info;
        const uint32_t vendor = uint32_t(v[0]) | (uint32_t(v[1]) << 8) |
                                (uint32_t(v[2]) << 16) | (uint32_t(v[3]) << 24);
        const uint16_t id = uint16_t(v[4] | (uint16_t(v[5]) << 8));
        // The CIE continues with sampleRate then channelMode; 0x10 is 48 kHz and
        // 0x20 is 44.1 kHz (a2dp_vendor_aptx_constants.h). Reading it instead of
        // assuming 48000 keeps the encoder and the resampler on the rate the
        // stream really runs at.
        const uint32_t cie_rate = (v[6] & 0x10u) ? 48000u : (v[6] & 0x20u) ? 44100u : 0u;
        if (vendor == 0x000000D7u && id == 0x0024u) {
            codec = kCodecAptxHd;
            rate = cie_rate ? cie_rate : 48000;
        } else if (vendor == 0x0000004Fu && id == 0x0001u) {
            codec = kCodecAptx;
            rate = cie_rate ? cie_rate : 48000;
        }
        if (codec != kCodecSbc) {
            ESP_LOGI(kTag, "vendor CIE rate byte 0x%02x -> %lu Hz", unsigned(v[6]),
                     (unsigned long)rate);
        }
    }
    // Resampling to a fixed 44.1 kHz feeds 48 kHz streams too slowly: the pitch
    // rises by 48/44.1 and the source FIFO starves on every read.
    if (rate) {
        const uint32_t format = stream_format_pack(codec, 2, rate);
        if (format != stream_format.load()) {
            stream_format.store(format, std::memory_order_release);
            // Request producer DSP reset and consumer FIFO drain without racing a blocked xStreamBufferSend.
            source_flush_gen.fetch_add(1, std::memory_order_acq_rel);
        }
    }
    {
        // Publish the negotiated format so the UI reports the codec that is
        // actually on the air instead of a hardcoded SBC.
        const uint32_t format = stream_format.load();
        const uint8_t ui_codec = stream_format_codec(format) == kCodecAptxHd ? BT_CODEC_APTX_HD
                               : stream_format_codec(format) == kCodecAptx ? BT_CODEC_APTX
                               : BT_CODEC_SBC;
        portENTER_CRITICAL(&info_lock);
        snapshot.codec = ui_codec;
        snapshot.sample_rate = stream_format_rate(format);
        ++snapshot.revision;
        portEXIT_CRITICAL(&info_lock);
    }
    ESP_LOGI(kTag, "A2DP TX codec 0x%02x (%s) at %lu Hz", unsigned(config.type),
             stream_codec_name(stream_format_codec(stream_format.load())),
             (unsigned long)stream_format_rate(stream_format.load()));
}

void a2dp_event(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param)
{
    const int role = active.load();
    /* 逐个事件留痕。AUDIO_CFG 静默丢失是最难猜的一种：
     * 协商日志（a2dp_ldac_decoder_configure）已经打了，我们却什么都没收到，
     * 到底是没发、发给了别的角色、还是发在 active 还没立起来的窗口里，只有全打出来才分得清。 */
    ESP_LOGI(kTag, "A2DP event %d role %d", int(event), role);
    if (role == BT_AUDIO_OFF) return;
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        if (role == BT_AUDIO_SEND) {
            const int reason = param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED
                ? int(param->conn_stat.disc_rsn) : -1;
            ESP_LOGI(kTag, "A2DP TX connection state=%d reason=%d", int(param->conn_stat.state),
                     reason);
        }
        if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
            portENTER_CRITICAL(&info_lock);
            memcpy(connected_peer, param->conn_stat.remote_bda, ESP_BD_ADDR_LEN);
            peer_connected = true;
            portEXIT_CRITICAL(&info_lock);
            esp_bt_gap_read_remote_name(param->conn_stat.remote_bda);
            state(BT_AUDIO_CONNECTED);
            if (role == BT_AUDIO_RECEIVE) {
                ESP_LOGI(kTag, "A2DP RX connected; waiting for remote audio");
                esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
            } else {
                esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);
            }
        } else if (param->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
            portENTER_CRITICAL(&info_lock);
            if (role == BT_AUDIO_SEND && peer_connected) pause_source.store(true);
            peer_connected = false;
            snapshot.title[0] = snapshot.artist[0] = 0;
            snapshot.device[0] = 0;
            snapshot.position_ms = snapshot.duration_ms = 0;
            snapshot.remote_playing = false;
            snapshot.codec = BT_CODEC_UNKNOWN;
            snapshot.sample_rate = 0;
            ++snapshot.revision;
            portEXIT_CRITICAL(&info_lock);
            streaming.store(BT_AUDIO_OFF);
            if (role == BT_AUDIO_SEND) bt_tx_probe_set_streaming(false);
            /* 链路没了，协商结果也一起作废：下次连上来必须重新拿到 AUDIO_CFG 才允许出声。 */
            if (role == BT_AUDIO_RECEIVE) reset_sink_audio();
            cover_id.fetch_add(1);
            state(BT_AUDIO_WAITING);
            if (role == BT_AUDIO_RECEIVE) esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        }
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        if (role == BT_AUDIO_RECEIVE) configure_sink(param->audio_cfg.mcc);
        else configure_source(param->audio_cfg.mcc);
        break;
    case ESP_A2D_AUDIO_STATE_EVT:
        if (role == BT_AUDIO_RECEIVE) {
            ESP_LOGI(kTag, "A2DP RX remote stream state %d", int(param->audio_stat.state));
        } else {
            ESP_LOGI(kTag, "A2DP TX stream state=%d", int(param->audio_stat.state));
            bt_tx_probe_set_streaming(param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED);
        }
        if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED) {
            streaming.store(role);
            state(BT_AUDIO_STREAMING);
            if (role == BT_AUDIO_RECEIVE && art_available) refresh_artwork_on_play(true);
        } else {
            streaming.store(BT_AUDIO_OFF);
            if (role == BT_AUDIO_RECEIVE) discard_sink_audio();
            portENTER_CRITICAL(&info_lock);
            const bool connected = peer_connected;
            portEXIT_CRITICAL(&info_lock);
            state(connected ? BT_AUDIO_CONNECTED : BT_AUDIO_WAITING);
        }
        break;
    case ESP_A2D_REPORT_SNK_DELAY_VALUE_EVT:
        if (role == BT_AUDIO_SEND) {
            ESP_LOGI(kTag, "A2DP TX sink delay=%u x 0.1ms",
                     unsigned(param->a2d_report_delay_value_stat.delay_value));
        }
        break;
    case ESP_A2D_MEDIA_CTRL_ACK_EVT:
        if (role == BT_AUDIO_SEND && param->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY &&
            param->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS) {
            esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
        }
        break;
    default: break;
    }
}

void receive_pcm(const uint8_t *pcm, uint32_t bytes)
{
    if (!sink_fifo || !sink_mutex || streaming.load(std::memory_order_acquire) != BT_AUDIO_RECEIVE) return;
    if (sink_flush_pending.load(std::memory_order_acquire)) return;
    // Use a FreeRTOS mutex (never a spinlock) so interrupts stay enabled while copying into PSRAM.
    if (xSemaphoreTake(sink_mutex, pdMS_TO_TICKS(2)) != pdTRUE) return;
    const auto format = sink_format.load(std::memory_order_acquire);
    if (!sink_flush_pending.load(std::memory_order_acquire) && format.rate) {
        const unsigned frame_bytes = format.frame_bytes();
        const size_t available = std::min<size_t>(bytes, xStreamBufferSpacesAvailable(sink_fifo));
        const size_t count = available - available % frame_bytes;
        if (count) xStreamBufferSend(sink_fifo, pcm, count, 0);
    }
    xSemaphoreGive(sink_mutex);
}

int32_t supply_pcm(uint8_t *dest, int32_t size)
{
    if (!dest || size <= 0) return 0;
    const bool sending = source_fifo && streaming.load(std::memory_order_acquire) == BT_AUDIO_SEND;
    const uint32_t gen = source_flush_gen.load(std::memory_order_acquire);
    if (source_cons_gen != gen) {
        if (source_fifo) {
            uint8_t drain[256];
            while (xStreamBufferReceive(source_fifo, drain, sizeof(drain), 0) > 0) {}
        }
        source_cons_gen = gen;
    }
    const size_t align = stream_format_codec(stream_format.load(std::memory_order_acquire)) == kCodecSbc ? 4U : 6U;
    const size_t want = size_t(size) - size_t(size) % align;
    const size_t count = sending ? xStreamBufferReceive(source_fifo, dest, want, 0) : 0;
    if (sending && count < size_t(size)) {
        tx_underrun.fetch_add(static_cast<uint32_t>(size - count), std::memory_order_relaxed);
    }
#if SGL_BT_TX_DIAGNOSTICS
    if (sending) bt_tx_probe_pcm(dest, count, size, xStreamBufferBytesAvailable(source_fifo));
#endif
    memset(dest + count, 0, size - count);
    return size;
}

void close_line()
{
    if (!line_rate) return;
    cs43131_set_pcm_mute(true);
    __real_i2s_output_stream_write_silence(line_rate / 20, 100);
    cs43131_power_down_headphone_playback();
    __real_i2s_output_stop();
    cs43131_finish_pcm_playback();
    line_rate = 0;
    applied_volume = -1;
    sink_last_l = 0;
    sink_last_r = 0;
    sink_was_underrun = true;
    sink_fill_ema = 0;
    sink_drift_frames = 0;
}

bool open_line(uint32_t rate)
{
    line_rate = rate;
    esp_err_t err = cs43131_prepare_pcm_playback_32bit(rate);
    if (err == ESP_OK) err = __real_i2s_output_stream_start_32bit(rate);
    if (err == ESP_OK) err = __real_i2s_output_stream_write_silence(256, 80);
    if (err == ESP_OK) err = cs43131_enable_asp_input();
    if (err == ESP_OK) err = __real_i2s_output_stream_write_silence(512, 80);
    if (err == ESP_OK) err = cs43131_prepare_headphone_playback(Cs43131OutputProfile::NormalHeadphones);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "Bluetooth output: %s", esp_err_to_name(err));
        close_line();
    }
    return err == ESP_OK;
}

__attribute__((noinline)) void play_sink()
{
    if (!sink_scratch) return;
    if (sink_flush_pending.load(std::memory_order_acquire)) {
        if (sink_mutex && xSemaphoreTake(sink_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            if (xStreamBufferReset(sink_fifo) == pdPASS) {
                sink_flush_pending.store(false, std::memory_order_release);
                sink_last_l = 0;
                sink_last_r = 0;
                sink_was_underrun = true;
                sink_fill_ema = 0;
                sink_drift_frames = 0;
            }
            xSemaphoreGive(sink_mutex);
        }
        if (sink_flush_pending.load(std::memory_order_acquire)) return;
    }
    const auto format = sink_format.load(std::memory_order_acquire);
    const uint32_t rate = format.rate;
    if (!rate) {
        close_line();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
        return;
    }
    uint8_t (&pcm)[768] = sink_scratch->pcm;
    int32_t (&output)[768 + 2] = sink_scratch->output;
    const unsigned frame_bytes = format.frame_bytes();
    if (!frame_bytes) {   /* 没有有效配置：一条 PCM 都不许解析，更不许进 I2S。 */
        close_line();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
        return;
    }
    const size_t want = sizeof(pcm) - sizeof(pcm) % frame_bytes;
    const size_t bytes = xStreamBufferReceive(sink_fifo, pcm, want, pdMS_TO_TICKS(7));
    if (streaming.load(std::memory_order_acquire) != BT_AUDIO_RECEIVE) return;
    if (!bytes) {
        if (line_rate == rate) {
            if (!sink_was_underrun && (sink_last_l != 0 || sink_last_r != 0)) {
                // Ramp down to 0 over 128 frames instead of stepping abruptly to silence.
                constexpr size_t ramp = 128;
                for (size_t i = 0; i < ramp; ++i) {
                    const int32_t scale = static_cast<int32_t>(ramp - 1 - i);
                    output[2 * i] = static_cast<int32_t>((static_cast<int64_t>(sink_last_l) * scale) / ramp);
                    output[2 * i + 1] = static_cast<int32_t>((static_cast<int64_t>(sink_last_r) * scale) / ramp);
                }
                __real_i2s_output_stream_write_pcm32(output, ramp, 55);
                sink_last_l = 0;
                sink_last_r = 0;
            } else {
                __real_i2s_output_stream_write_silence(128, 55);
            }
            sink_was_underrun = true;
            sink_fill_ema = 0;
        }
        return;
    }
    if (line_rate != rate) {
        ESP_LOGI(kTag, "A2DP RX opening output at %lu Hz after receiving decoded PCM", (unsigned long)rate);
        close_line();
        if (!open_line(rate)) { streaming.store(BT_AUDIO_OFF); state(BT_AUDIO_ERROR); return; }
    }
    const int target = volume.load();
    if (applied_volume != target) {
        cs43131_set_pcm_volume_attenuation(attenuation(target));
        cs43131_set_pcm_mute(target == 0);
        applied_volume = target;
    }
    size_t frames = bytes / frame_bytes;
    const auto sample = [&](const uint8_t *p) -> int32_t {
        if (format.sample_bytes == 4) {
            int32_t value;
            memcpy(&value, p, sizeof(value));
            return value;
        }
        const bool packed24 = format.sample_bytes == 3;
        const uint8_t high = p[packed24 ? 2 : 1];
        const uint8_t mid = p[packed24 ? 1 : 0];
        const uint8_t low = packed24 ? p[0] : 0;
        return static_cast<int32_t>(uint32_t(high) << 24 | uint32_t(mid) << 16 | uint32_t(low) << 8);
    };
    for (size_t i = 0; i < frames; ++i) {
        const uint8_t *input = pcm + i * frame_bytes;
        output[2 * i] = sample(input);
        output[2 * i + 1] = format.mono ? output[2 * i] : sample(input + format.sample_bytes);
    }
    if (sink_was_underrun && frames > 0) {
        // Short 64-frame linear fade-in after underrun or stream start to suppress pops.
        const size_t ramp = std::min<size_t>(frames, 64);
        for (size_t i = 0; i < ramp; ++i) {
            const int32_t scale = static_cast<int32_t>(i + 1);
            output[2 * i] = static_cast<int32_t>((static_cast<int64_t>(output[2 * i]) * scale) / ramp);
            output[2 * i + 1] = static_cast<int32_t>((static_cast<int64_t>(output[2 * i + 1]) * scale) / ramp);
        }
        sink_was_underrun = false;
    } else if (frames >= 4) {
        // Gentle asynchronous clock-drift compensation: keep sink_fifo centered near ~50 ms
        // by smoothly dropping/inserting at most 1 frame every 512 frames (~+/-0.19% pull).
        const int32_t buffered = static_cast<int32_t>(xStreamBufferBytesAvailable(sink_fifo));
        const int32_t target_bytes = std::clamp<int32_t>(
            static_cast<int32_t>((static_cast<uint64_t>(rate) * frame_bytes * 50ULL) / 1000ULL),
            8192, static_cast<int32_t>(kReceivePcmSize / 2));
        if (sink_fill_ema == 0) sink_fill_ema = buffered;
        else sink_fill_ema += (buffered - sink_fill_ema) >> 4;
        sink_drift_frames += static_cast<uint32_t>(frames);
        if (sink_drift_frames >= 512) {
            if (sink_fill_ema > target_bytes + target_bytes / 2) {
                // Remote clock slightly faster: blend last two frames into one to drop 1 frame.
                const size_t n = frames - 2;
                output[2 * n] = static_cast<int32_t>((static_cast<int64_t>(output[2 * n]) + output[2 * (n + 1)]) >> 1);
                output[2 * n + 1] = static_cast<int32_t>((static_cast<int64_t>(output[2 * n + 1]) + output[2 * (n + 1) + 1]) >> 1);
                --frames;
                sink_drift_frames = 0;
            } else if (sink_fill_ema < target_bytes / 2) {
                // Remote clock slightly slower: insert 1 midpoint-interpolated frame at the tail.
                const size_t n = frames - 1;
                const int32_t tail_l = output[2 * n];
                const int32_t tail_r = output[2 * n + 1];
                output[2 * n] = static_cast<int32_t>((static_cast<int64_t>(output[2 * (n - 1)]) + tail_l) >> 1);
                output[2 * n + 1] = static_cast<int32_t>((static_cast<int64_t>(output[2 * (n - 1) + 1]) + tail_r) >> 1);
                output[2 * (n + 1)] = tail_l;
                output[2 * (n + 1) + 1] = tail_r;
                ++frames;
                sink_drift_frames = 0;
            }
        }
    }
    if (frames > 0) {
        sink_last_l = output[2 * (frames - 1)];
        sink_last_r = output[2 * (frames - 1) + 1];
    }
    if (streaming.load(std::memory_order_acquire) == BT_AUDIO_RECEIVE) {
        __real_i2s_output_stream_write_pcm32(output, frames, 55);
    }
}

__attribute__((noinline)) esp_err_t start_stack(int role)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
    esp_bt_controller_config_t config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
#pragma GCC diagnostic pop
    /* 每一步都记名字：切角色失败时只剩一行 "Bluetooth startup: xxx" 根本定位不到
     * 是哪个 esp_* 回的错，而 SEND→RECEIVE 恰恰是最容易失败的那条路。 */
    const char *at = "controller_init";
    esp_err_t err = esp_bt_controller_init(&config);
    if (err == ESP_OK) {
        controller_up = true;
        at = "controller_enable";
        err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
    }
    if (err == ESP_OK) {
        at = "bluedroid_init";
        err = esp_bluedroid_init();
    }
    if (err == ESP_OK) {
        host_up = true;
        at = "bluedroid_enable";
        err = esp_bluedroid_enable();
    }
    if (err == ESP_OK) {
        at = "gap_callback";
        err = esp_bt_gap_register_callback(gap_event);
    }
    if (err == ESP_OK) {
        at = "gap_name";
        err = esp_bt_gap_set_device_name(kName);
    }
    if (err == ESP_OK) {
        at = "gap_iocap";
        esp_bt_io_cap_t cap = ESP_BT_IO_CAP_NONE;
        err = esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &cap, sizeof(cap));
    }
    if (err == ESP_OK) {
        at = "avrc_ct_init";
        err = esp_avrc_ct_init();
    }
    if (err == ESP_OK) {
        avrc_up = true;
        at = "avrc_ct_callback";
        err = esp_avrc_ct_register_callback(avrc_event);
    }
    if (err == ESP_OK) {
        at = "a2d_callback";
        err = esp_a2d_register_callback(a2dp_event);
    }
    if (err == ESP_OK) {
        at = role == BT_AUDIO_RECEIVE ? "a2d_sink_init" : "a2d_source_init";
        err = role == BT_AUDIO_RECEIVE ? esp_a2d_sink_init() : esp_a2d_source_init();
    }
    if (err == ESP_OK) {
        profile_up = true;
        profile_role = role;   /* init 成功那一刻就记账，后面拆栈只认它 */
        at = "a2d_data_callback";
        err = role == BT_AUDIO_RECEIVE ? esp_a2d_sink_register_data_callback(receive_pcm)
                                       : esp_a2d_source_register_data_callback(supply_pcm);
    }
    if (err == ESP_OK) {
        state(BT_AUDIO_WAITING);
        if (role == BT_AUDIO_RECEIVE) {
            at = "scan_mode";
            err = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
        } else {
            at = "start_discovery";
            err = esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0);
        }
    }
    if (err != ESP_OK) ESP_LOGE(kTag, "start_stack(role %d) failed at %s: %s",
                                role, at, esp_err_to_name(err));
    return err;
}

/* 等某个条件成立，最多 timeout_ms，每 10 ms 看一次。 */
template <typename Pred>
bool wait_until(Pred done, int timeout_ms)
{
    for (int waited = 0; waited <= timeout_ms; waited += 10) {
        if (done()) return true;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return done();
}

__attribute__((noinline)) void stop_stack(int role)
{
    /* 幂等：启动失败路径上 stop_stack 会被第二次调用（而且带的是目标角色）。
     * 第一次已经拆干净了，再来一次只会拿错角色去 deinit 一个不存在的 profile，
     * 把 g_a2dp_on_deinit / AVRC 的 init magic 这些内部标志搅乱。 */
    if (!host_up && !controller_up && !profile_up && !avrc_up) {
        streaming.store(BT_AUDIO_OFF);
        active.store(BT_AUDIO_OFF);
        return;
    }
    streaming.store(BT_AUDIO_OFF);
    if (role == BT_AUDIO_SEND) bt_tx_probe_set_streaming(false);
    pause_source.store(false);
    if (role == BT_AUDIO_RECEIVE) close_line();
    if (role == BT_AUDIO_SEND) audio_service_stop(true);
    active.store(BT_AUDIO_OFF);
    if (host_up && esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED) {
        esp_bd_addr_t address;
        portENTER_CRITICAL(&info_lock);
        const bool connected = peer_connected;
        memcpy(address, connected_peer, ESP_BD_ADDR_LEN);
        portEXIT_CRITICAL(&info_lock);
        if (role == BT_AUDIO_SEND) esp_bt_gap_cancel_discovery();
        else esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
        if (connected && profile_up) {
            /* 按真正 init 过的 profile 断链，不按参数：参数在失败路径上可能是目标角色。 */
            if (profile_role == BT_AUDIO_RECEIVE) esp_a2d_sink_disconnect(address);
            else if (profile_role == BT_AUDIO_SEND) esp_a2d_source_disconnect(address);
            /* 断链是异步的：等链路真的没了再 deinit，否则对端事件会打到已释放的上下文。 */
            wait_until([] {
                portENTER_CRITICAL(&info_lock);
                const bool still = peer_connected;
                portEXIT_CRITICAL(&info_lock);
                return !still;
            }, 1500);
        }
        /* deinit 顺序是硬性的：AVRC CT 必须先于 A2DP（否则 Bluedroid 会告警并留下悬挂状态）。 */
        if (avrc_up) {
            esp_avrc_ct_deinit();
            avrc_up = false;
        }
        if (profile_up) {
            ESP_LOGI(kTag, "A2DP %s deinit (requested role %d)",
                     profile_role == BT_AUDIO_RECEIVE ? "sink" : "source", role);
            const esp_err_t off = profile_role == BT_AUDIO_RECEIVE ? esp_a2d_sink_deinit()
                                : profile_role == BT_AUDIO_SEND ? esp_a2d_source_deinit() : ESP_OK;
            /* 这里以前不看返回值。source 还挂着一个已连接的耳机时 deinit 会失败，
             * 但 profile_up 照样被清掉，下一次 sink_init 就变成在残骸上空转。 */
            if (off != ESP_OK) ESP_LOGE(kTag, "A2DP deinit failed: %s", esp_err_to_name(off));
            profile_up = false;
            profile_role = BT_AUDIO_OFF;
        }
        const esp_err_t off = esp_bluedroid_disable();
        if (off != ESP_OK) ESP_LOGE(kTag, "bluedroid disable failed: %s", esp_err_to_name(off));
        /* disable() 返回时状态只是 INITIALIZED，而 BTA 内部还有一个
         * BTA_DISABLE_DELAY = 200 ms 的延迟关闭；紧接着 deinit 会把那段
         * 延迟工作连同上下文一起释放，200 ms 后它再踩回来就是这段崩溃。
         * 所以先等状态回到 INITIALIZED，再多留 300 ms 给它收尾。 */
        if (!wait_until([] {
                return esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_INITIALIZED;
            }, 2000)) {
            ESP_LOGW(kTag, "bluedroid did not settle after disable (status %d)",
                     (int)esp_bluedroid_get_status());
        }
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    if (host_up) {
        const esp_err_t now = esp_bluedroid_deinit();
        if (now != ESP_OK) ESP_LOGW(kTag, "bluedroid deinit: %s", esp_err_to_name(now));
        host_up = false;
    }
    if (controller_up) {
        if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) {
            const esp_err_t off = esp_bt_controller_disable();
            if (off != ESP_OK) ESP_LOGE(kTag, "controller disable failed: %s", esp_err_to_name(off));
        }
        if (!wait_until([] { return esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED; }, 500)) {
            ESP_LOGW(kTag, "controller still enabled after disable (status %d)",
                     (int)esp_bt_controller_get_status());
        }
        const esp_err_t gone = esp_bt_controller_deinit();
        if (gone != ESP_OK) ESP_LOGE(kTag, "controller deinit failed: %s", esp_err_to_name(gone));
        controller_up = false;
    }
    reset_artwork();
    /* 拆栈 = 这一轮的协商结果全部作废：接收侧的格式/帧长、发送侧的编码格式、
     * 重采样相位、时钟偏差计数。少清一个，下一轮就可能拿旧配置解析新流。 */
    sink_format.store(SinkFormat{}, std::memory_order_release);
    sink_flush_pending.store(true, std::memory_order_release);
    peer_abs_volume.store(false, std::memory_order_release);
    bt_tx_virtual_hw.store(false, std::memory_order_release);
    stream_format.store(stream_format_pack(kCodecSbc, 2, kSourceRate));
    stream_rate_mismatch.store(0);
    source_flush_gen.fetch_add(1, std::memory_order_acq_rel);
    pause_source.store(false);
    if (sink_fifo) xStreamBufferReset(sink_fifo);
    if (source_fifo) xStreamBufferReset(source_fifo);
    if (role == BT_AUDIO_RECEIVE) release_local_workspace.store(false);
}

bool init_fifo(int role)
{
    if (role == BT_AUDIO_RECEIVE) {
        if (!sink_mutex) {
            sink_mutex = xSemaphoreCreateMutexStatic(&sink_mutex_buf);
        }
        if (!sink_scratch) {
            sink_scratch = static_cast<SinkScratch *>(
                heap_caps_malloc(sizeof(SinkScratch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (!sink_scratch) return false;
        }
    }
    auto &fifo = role == BT_AUDIO_RECEIVE ? sink_fifo : source_fifo;
    auto &storage = role == BT_AUDIO_RECEIVE ? sink_storage : source_storage;
    if (fifo) return true;
    const size_t capacity = role == BT_AUDIO_RECEIVE ? kReceivePcmSize : kPcmSize;
    storage = static_cast<uint8_t *>(heap_caps_malloc(capacity + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!storage) return false;
    fifo = xStreamBufferCreateStatic(capacity + 1, 256, storage,
                                     role == BT_AUDIO_RECEIVE ? &sink_buffer : &source_buffer);
    return fifo != nullptr;
}

__attribute__((noinline)) void apply_command(const Command &cmd)
{
    const int role = active.load();
    bt_audio_info_t info;
    bt_audio_info(&info);
    if (cmd.type == Action::Connect && role == BT_AUDIO_SEND && info.state == BT_AUDIO_WAITING) {
        esp_bd_addr_t address;
        memcpy(address, cmd.address, ESP_BD_ADDR_LEN);
        esp_bt_gap_cancel_discovery();
        if (esp_a2d_source_connect(address) == ESP_OK) {
            state(BT_AUDIO_CONNECTING);
        }
    } else if (cmd.type == Action::Scan && role == BT_AUDIO_SEND && info.state == BT_AUDIO_WAITING) {
        portENTER_CRITICAL(&info_lock);
        const bool running = discovery;
        portEXIT_CRITICAL(&info_lock);
        if (!running) esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0);
    } else if (cmd.type == Action::Volume && role == BT_AUDIO_SEND && peer_abs_volume.load(std::memory_order_acquire)) {
        esp_avrc_ct_send_set_absolute_volume_cmd(tl(), cmd.value);
    } else if (cmd.type == Action::Remote && role == BT_AUDIO_RECEIVE && info.remote_controls) {
        const int key = cmd.value == BT_AUDIO_PREVIOUS ? ESP_AVRC_PT_CMD_BACKWARD :
                        cmd.value == BT_AUDIO_NEXT ? ESP_AVRC_PT_CMD_FORWARD :
                        info.remote_playing ? ESP_AVRC_PT_CMD_PAUSE : ESP_AVRC_PT_CMD_PLAY;
        ESP_LOGI(kTag, "AVRCP user transport command 0x%02x", unsigned(key));
        esp_avrc_ct_send_passthrough_cmd(tl(), key, ESP_AVRC_PT_CMD_STATE_PRESSED);
        esp_avrc_ct_send_passthrough_cmd(tl(), key, ESP_AVRC_PT_CMD_STATE_RELEASED);
    }
}

void bt_task(void *)
{
    int current = BT_AUDIO_OFF;
    int64_t last_poll = 0;
    for (;;) {
        int request = desired.load();
        if (request != current) {
            transitioning.store(true);
            // Recheck after publishing the transition so a quick Back cannot leave a stale stop pending.
            request = desired.load();
            if (request == current) {
                transitioning.store(false);
                continue;
            }
            if (current != BT_AUDIO_OFF) {
                /* 拆栈又慢又不可重入：先等目标稳定 250 ms 再动手，
                 * 否则 UI 来回切会把蓝牙栈反复拆装，最后把 BTU 任务踩坏。 */
                int64_t stable = esp_timer_get_time();

                for (;;) {
                    vTaskDelay(pdMS_TO_TICKS(20));
                    const int next = desired.load();
                    if (next != request) {
                        request = next;
                        stable = esp_timer_get_time();
                    } else if (esp_timer_get_time() - stable >= 250000) {
                        break;
                    }
                }
                if (request == current) {   /* 又切回来了，这一趟什么都不用做 */
                    transitioning.store(false);
                    continue;
                }
            }
            if (current != BT_AUDIO_OFF) stop_stack(current);
            current = request;
            reset_info(current);
            if (current != BT_AUDIO_OFF) {
                release_local_workspace.store(current == BT_AUDIO_RECEIVE);
                const bool ready = init_fifo(current) && audio_service_stop(true);
                if (ready) active.store(current);
                const esp_err_t result = ready ? start_stack(current) : ESP_FAIL;
                if (result != ESP_OK) {
                    stop_stack(current);
                    state(BT_AUDIO_ERROR);
                    ESP_LOGW(kTag, "Bluetooth startup: %s", esp_err_to_name(result));
                }
            }
            transitioning.store(false);
        }
        Command command;
        while (xQueueReceive(actions, &command, 0) == pdTRUE) apply_command(command);
        if (pause_source.exchange(false) && active.load() == BT_AUDIO_SEND) audio_service_pause(false);
        if (streaming.load() == BT_AUDIO_SEND && source_fifo != nullptr) {
            bt_tx_probe_log();
            const int64_t now = esp_timer_get_time();
            if (now - last_tx_log >= 5000000) {
                const uint32_t frames = tx_frames.load();
                unsigned rate = 0;
                if (last_tx_log != 0) {
                    rate = static_cast<unsigned>(static_cast<uint64_t>(frames - last_tx_frames) *
                                                 1000000ULL /
                                                 static_cast<uint64_t>(now - last_tx_log));
                }
                last_tx_log = now;
                last_tx_frames = frames;
                ESP_LOGI(kTag, "A2DP TX pcm: filled=%u/%u rate=%u/s stalls=%lu underrun=%lu",
                         (unsigned)xStreamBufferBytesAvailable(source_fifo), (unsigned)kPcmSize,
                         rate, (unsigned long)tx_stalled.load(), (unsigned long)tx_underrun.load());
            }
        }
        if (streaming.load() == BT_AUDIO_RECEIVE && current == BT_AUDIO_RECEIVE) play_sink();
        else {
            close_line();
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(30));
        }
        if (active.load() != BT_AUDIO_OFF && esp_timer_get_time() - last_poll > 1200000) {
            last_poll = esp_timer_get_time();
            if (current == BT_AUDIO_RECEIVE) {
                portENTER_CRITICAL(&info_lock);
                const bool has_controls = snapshot.remote_controls;
                portEXIT_CRITICAL(&info_lock);
                if (has_controls) esp_avrc_ct_send_get_play_status_cmd(tl());
            }
        }
    }
}
} // namespace

bool bt_audio_select(int role)
{
    if (role < BT_AUDIO_OFF || role > BT_AUDIO_SEND) return false;
    if (!worker && role != BT_AUDIO_OFF) {
        actions = xQueueCreate(8, sizeof(Command));
        if (!actions) return false;
        if (xTaskCreatePinnedToCore(bt_task, "sgl_bt", 7168, nullptr, 4, &worker, 0) != pdPASS) {
            vQueueDelete(actions);
            actions = nullptr;
            return false;
        }
    }
    desired.store(role);
    if (worker) xTaskNotifyGive(worker);
    return true;
}

void bt_audio_info(bt_audio_info_t *info)
{
    portENTER_CRITICAL(&info_lock);
    *info = snapshot;
    portEXIT_CRITICAL(&info_lock);
}

void bt_audio_connect(int index)
{
    if (!actions || index < 0 || index >= BT_AUDIO_MAX_PEERS) return;
    Command command = {Action::Connect, static_cast<uint8_t>(index), {}};
    portENTER_CRITICAL(&info_lock);
    const bool visible = index < snapshot.peer_count;
    if (visible) memcpy(command.address, peers[index], ESP_BD_ADDR_LEN);
    portEXIT_CRITICAL(&info_lock);
    if (visible && xQueueSend(actions, &command, 0) == pdTRUE) xTaskNotifyGive(worker);
}

void bt_audio_remote(int command)
{
    if (!actions) return;
    const Command request = {Action::Remote, static_cast<uint8_t>(command), {}};
    if (xQueueSend(actions, &request, 0) == pdTRUE) xTaskNotifyGive(worker);
}

void bt_audio_scan()
{
    const Command request = {Action::Scan, 0, {}};
    if (actions && xQueueSend(actions, &request, 0) == pdTRUE) xTaskNotifyGive(worker);
}

void bt_audio_volume(int percent)
{
    percent = std::clamp(percent, 0, 100);
    const uint32_t gain = percent
        ? static_cast<uint32_t>(std::llround(16777216.0 * std::pow(10.0, -attenuation(percent) / 40.0)))
        : 0U;
    source_gain_q24.store(std::min<uint32_t>(gain, 1U << 24), std::memory_order_release);
    volume.store(percent, std::memory_order_release);
    if (active.load(std::memory_order_acquire) == BT_AUDIO_SEND &&
        peer_abs_volume.load(std::memory_order_acquire) && actions && worker) {
        const Command request = {Action::Volume, static_cast<uint8_t>((percent * 127 + 50) / 100), {}};
        if (xQueueSend(actions, &request, 0) == pdTRUE) xTaskNotifyGive(worker);
    }
}

bool bt_audio_blocks_local()
{
    const int role = desired.load();
    const int mode = active.load();
    return transitioning.load() || mode != role || role == BT_AUDIO_RECEIVE ||
           (role == BT_AUDIO_SEND && streaming.load() != BT_AUDIO_SEND);
}

// Bluedroid labels the media feeding rate and the SBC encoder with this value.
// It must be the rate the stream was negotiated at, not the local default
// capability, or the sink receives fewer samples per second than it plays.
extern "C" uint32_t bt_audio_source_rate()
{
    return stream_format_rate(stream_format.load());
}

// Which encoder the negotiated stream uses: kCodecSbc, kCodecAptx or kCodecAptxHd.
extern "C" uint32_t bt_audio_source_codec()
{
    return stream_format_codec(stream_format.load());
}

// Called with the sample rate decoded from the frames actually put on the air.
// A silent disagreement is exactly the defect that made audio drop out every
// couple of seconds, so it is reported once and counted.
extern "C" void bt_audio_report_stream_rate(uint32_t hertz)
{
    if (hertz == 0) return;
    const uint32_t expected = stream_format_rate(stream_format.load());
    if (expected == 0 || hertz == expected) return;
    if (stream_rate_mismatch.fetch_add(1) == 0) {
        ESP_LOGE(kTag, "stream rate mismatch: negotiated %lu Hz, on air %lu Hz",
                 (unsigned long)expected, (unsigned long)hertz);
    }
}

const uint8_t *bt_audio_cover(uint16_t *w, uint16_t *h, cover_pixel_format_t *format)
{
    return local_media_cover(cover_id.load() | 0x80000000U, w, h, format);
}

extern "C" bool cs43131_output_bypassed(void)
{
    return bt_tx_virtual_hw.load(std::memory_order_acquire) ||
           active.load(std::memory_order_acquire) == BT_AUDIO_SEND;
}

extern "C" esp_err_t __wrap_i2s_output_stream_start_32bit(uint32_t rate)
{
    source_rate = rate;
    reset_source_dsp();
    if (active.load(std::memory_order_acquire) == BT_AUDIO_SEND) {
        // Bypass real I2S DMA (saves 16-52 KB internal DMA RAM) and CS43131 power while streaming over BT.
        bt_tx_virtual_hw.store(true, std::memory_order_release);
        return ESP_OK;
    }
    bt_tx_virtual_hw.store(false, std::memory_order_release);
    return __real_i2s_output_stream_start_32bit(rate);
}

extern "C" esp_err_t __wrap_i2s_output_stream_write_silence(size_t frames, uint32_t timeout)
{
    if (bt_tx_virtual_hw.load(std::memory_order_acquire)) {
        // Keep AudioTask paced when paused in BT TX mode without busy-spinning Core 0.
        vTaskDelay(pdMS_TO_TICKS(frames >= 128 ? 5 : 1));
        return ESP_OK;
    }
    return __real_i2s_output_stream_write_silence(frames, timeout);
}

extern "C" esp_err_t __wrap_i2s_output_stop(void)
{
    if (bt_tx_virtual_hw.exchange(false, std::memory_order_acq_rel)) {
        return ESP_OK;
    }
    return __real_i2s_output_stop();
}

extern "C" bool __wrap_i2s_output_is_started(void)
{
    if (bt_tx_virtual_hw.load(std::memory_order_acquire)) {
        return true;
    }
    return __real_i2s_output_is_started();
}

extern "C" uint32_t __wrap_i2s_output_sample_rate_hz(void)
{
    if (bt_tx_virtual_hw.load(std::memory_order_acquire)) {
        return source_rate;
    }
    return __real_i2s_output_sample_rate_hz();
}

// The pinned audio backend retains its decode workspace on a normal Stop.
// Bluetooth RX returns both buffers even when that track cannot deep-suspend.
extern "C" void __wrap__Z27audio_decode_workspace_trimP20AudioDecodeWorkspacejj(
    AudioDecodeWorkspace *workspace, size_t input_bytes, size_t decoded_bytes)
{
    if (release_local_workspace.load()) {
        input_bytes = 0;
        decoded_bytes = 0;
    }
    __real__Z27audio_decode_workspace_trimP20AudioDecodeWorkspacejj(workspace, input_bytes, decoded_bytes);
}

// While sending, the A2DP link is the master clock: push whole frames and let a
// bounded blocking send pace the decoder. Truncating a block because the FIFO is
// momentarily full loses samples mid-stream, which is heard as crackle.
static void push_source_bytes(const uint8_t *bytes, size_t total, uint32_t frame_count)
{
    size_t sent = 0;

    tx_frames.fetch_add(frame_count, std::memory_order_relaxed);
    while (sent < total) {
        // The FIFO holds ~227 ms (24-bit) / ~371 ms (16-bit), so waiting here cannot
        // starve the sink; dropping on a transient Bluetooth hiccup is what is audible.
        const size_t wrote = xStreamBufferSend(source_fifo, bytes + sent, total - sent,
                                               pdMS_TO_TICKS(120));
        if (wrote == 0) {
            tx_stalled.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        sent += wrote;
    }
}

extern "C" esp_err_t __wrap_i2s_output_stream_write_pcm32(const int32_t *pcm, size_t frames, uint32_t timeout)
{
    const int role = active.load(std::memory_order_acquire);
    // The sink worker owns PCM output while receiving Bluetooth audio.
    if (role == BT_AUDIO_RECEIVE) return ESP_OK;
    if (role != BT_AUDIO_SEND) return __real_i2s_output_stream_write_pcm32(pcm, frames, timeout);
    // Nothing is routed to the jack while sending, so the decoder is paced by the
    // A2DP FIFO alone.
    if (frames == 0 || pcm == nullptr) return ESP_OK;
    if (streaming.load(std::memory_order_acquire) != BT_AUDIO_SEND || source_fifo == nullptr || source_rate == 0) {
        // With no link to drain the FIFO the decoder would free-run and starve Core 0.
        vTaskDelay(pdMS_TO_TICKS(5));
        return ESP_OK;
    }

    const uint32_t gen = source_flush_gen.load(std::memory_order_acquire);
    if (source_prod_gen != gen) {
        reset_source_dsp();
        source_prod_gen = gen;
    }

    const uint32_t fmt = stream_format.load(std::memory_order_acquire);
    const uint32_t codec = stream_format_codec(fmt);
    const uint32_t target = stream_format_rate(fmt);
    const bool packed24 = (codec != kCodecSbc); // Both Classic aptX and aptX HD consume native 24-bit input.
    const uint32_t gain_q24 = peer_abs_volume.load(std::memory_order_acquire)
        ? (1U << 24)
        : source_gain_q24.load(std::memory_order_acquire);

    // 768 bytes holds 128 stereo 24-bit frames (6 B/frame) or 192 stereo 16-bit frames (4 B/frame).
    uint8_t *const out_buf = source_out_buf;
    size_t used_bytes = 0;
    uint32_t used_frames = 0;
    const size_t frame_bytes = packed24 ? 6U : 4U;

    auto emit = [&](int32_t l24, int32_t r24) {
        if (gain_q24 != (1U << 24)) {
            l24 = clamp24((static_cast<int64_t>(l24) * gain_q24 + (1LL << 23)) >> 24);
            r24 = clamp24((static_cast<int64_t>(r24) * gain_q24 + (1LL << 23)) >> 24);
        } else {
            l24 = clamp24(l24);
            r24 = clamp24(r24);
        }
        if (packed24) {
            out_buf[used_bytes + 0] = static_cast<uint8_t>(l24 & 0xFF);
            out_buf[used_bytes + 1] = static_cast<uint8_t>((l24 >> 8) & 0xFF);
            out_buf[used_bytes + 2] = static_cast<uint8_t>((l24 >> 16) & 0xFF);
            out_buf[used_bytes + 3] = static_cast<uint8_t>(r24 & 0xFF);
            out_buf[used_bytes + 4] = static_cast<uint8_t>((r24 >> 8) & 0xFF);
            out_buf[used_bytes + 5] = static_cast<uint8_t>((r24 >> 16) & 0xFF);
        } else {
            // TPDF dither in 24-bit domain before quantizing to 16-bit for SBC.
            const int16_t l16 = clamp16((l24 + tpdf_dither8()) >> 8);
            const int16_t r16 = clamp16((r24 + tpdf_dither8()) >> 8);
            out_buf[used_bytes + 0] = static_cast<uint8_t>(l16 & 0xFF);
            out_buf[used_bytes + 1] = static_cast<uint8_t>((l16 >> 8) & 0xFF);
            out_buf[used_bytes + 2] = static_cast<uint8_t>(r16 & 0xFF);
            out_buf[used_bytes + 3] = static_cast<uint8_t>((r16 >> 8) & 0xFF);
        }
        used_bytes += frame_bytes;
        ++used_frames;
        if (used_bytes == sizeof(source_out_buf)) {
            push_source_bytes(out_buf, used_bytes, used_frames);
            used_bytes = 0;
            used_frames = 0;
        }
    };

    // Fast bypass when source rate already matches target rate (most common 44.1k/48k case).
    if (source_rate == target) {
        for (size_t frame = 0; frame < frames; ++frame) {
            emit(pcm[frame * 2] >> 8, pcm[frame * 2 + 1] >> 8);
        }
        if (used_bytes) push_source_bytes(out_buf, used_bytes, used_frames);
        return ESP_OK;
    }

    // Determine how many 2:1 half-band anti-aliasing decimation stages are needed for Hi-Res inputs
    // (e.g., 88.2/96 kHz -> 1 stage, 176.4/192 kHz -> 2 stages) before any fractional cubic resampling.
    uint32_t eff_rate = source_rate;
    int decim_stages = 0;
    while (decim_stages < 2 && eff_rate >= target + (target >> 1)) {
        eff_rate >>= 1;
        ++decim_stages;
    }
    const bool direct_after_decim = (eff_rate == target);

    // Fast path for integer 2:1 Hi-Res decimation (96k -> 48k, 88.2k -> 44.1k).
    if (decim_stages == 1 && direct_after_decim) {
        HalfBand2x &hb = hb_stage[0];
        for (size_t frame = 0; frame < frames; ++frame) {
            int32_t out_l = 0, out_r = 0;
            if (hb.push(pcm[frame * 2] >> 8, pcm[frame * 2 + 1] >> 8, out_l, out_r)) {
                emit(out_l, out_r);
            }
        }
        if (used_bytes) push_source_bytes(out_buf, used_bytes, used_frames);
        return ESP_OK;
    }

    const uint64_t step_q32 = direct_after_decim
        ? (1ULL << 32)
        : (((static_cast<uint64_t>(eff_rate) << 32) + target / 2) / target);

    for (size_t frame = 0; frame < frames; ++frame) {
        int32_t in_l = pcm[frame * 2] >> 8;
        int32_t in_r = pcm[frame * 2 + 1] >> 8;

        bool ready = true;
        for (int s = 0; s < decim_stages; ++s) {
            int32_t fl = 0, fr = 0;
            if (!hb_stage[s].push(in_l, in_r, fl, fr)) {
                ready = false;
                break;
            }
            in_l = fl;
            in_r = fr;
        }
        if (!ready) continue;

        if (direct_after_decim) {
            emit(in_l, in_r);
            continue;
        }

        if (!resample_primed) {
            for (int i = 0; i < 4; ++i) {
                resample_hist_l[i] = in_l;
                resample_hist_r[i] = in_r;
            }
            phase_q32 = 0;
            resample_primed = true;
        }
        resample_hist_l[0] = resample_hist_l[1];
        resample_hist_l[1] = resample_hist_l[2];
        resample_hist_l[2] = resample_hist_l[3];
        resample_hist_l[3] = in_l;
        resample_hist_r[0] = resample_hist_r[1];
        resample_hist_r[1] = resample_hist_r[2];
        resample_hist_r[2] = resample_hist_r[3];
        resample_hist_r[3] = in_r;

        while (phase_q32 < (1ULL << 32)) {
            const int32_t frac = static_cast<int32_t>(phase_q32 >> 16);
            const int32_t out_l = cubic_sample(resample_hist_l[0], resample_hist_l[1],
                                               resample_hist_l[2], resample_hist_l[3], frac);
            const int32_t out_r = cubic_sample(resample_hist_r[0], resample_hist_r[1],
                                               resample_hist_r[2], resample_hist_r[3], frac);
            emit(out_l, out_r);
            phase_q32 += step_q32;
        }
        phase_q32 -= (1ULL << 32);
    }
    if (used_bytes) push_source_bytes(out_buf, used_bytes, used_frames);
    return ESP_OK;
}

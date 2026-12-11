#include "i2s_output.h"

#include <string.h>

#include "app_diag_config.h"
#include "audio_rate_profile.h"
#include "board_pins.h"
#include "driver/i2s_std.h"
#include "esp_clk_tree.h"
#include "esp_log.h"
#if APP_DIAG_PCM_FEED
#include "esp_timer.h"
#endif

static const char *const TAG = "I2S";
enum { DMA_FRAMES = 256, PCM24_DMA_FRAMES = 240, PCM32_FRAME_BYTES = 2 * sizeof(int32_t), SILENCE_FRAMES = 64 };
static const int32_t silence[2 * SILENCE_FRAMES];
static const PcmOutputFormat pcm32 = {32, 32};
static i2s_chan_handle_t tx;
static uint32_t active_rate;
static PcmOutputFormat active_format;
static i2s_mclk_multiple_t active_mclk_multiple;

#if APP_DIAG_PCM_FEED
static struct {
    int64_t window, last_end;
    uint32_t gap_max, write_max, calls, timeouts, partial;
} perf;
#endif

static esp_err_t start(uint32_t rate, unsigned descriptor_override, PcmOutputFormat format,
                       i2s_mclk_multiple_t mclk_multiple)
{
    if (active_rate != 0) {
        const bool same_stream = active_rate == rate && active_format.data_bits == format.data_bits &&
                                 active_format.slot_bits == format.slot_bits && active_mclk_multiple == mclk_multiple;
        return same_stream ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    AudioRateProfile profile = {0};
    if (!audio_rate_profile_get(rate, &profile)) return ESP_ERR_NOT_SUPPORTED;

    // A failed channel deletion can be retried without losing its handle.
    esp_err_t err = i2s_output_stop();
    if (err != ESP_OK) return err;

    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    channel.dma_desc_num = descriptor_override ? descriptor_override : profile.i2s_dma_desc_num;
    // ESP32-S31 DMA packs 24-bit samples in three bytes and needs groups of three frames.
    channel.dma_frame_num = format.data_bits == 24 ? PCM24_DMA_FRAMES : DMA_FRAMES;
    err = i2s_new_channel(&channel, &tx, NULL);
    if (err != ESP_OK) return err;

    // S31 MCLK is internal. The DAC has its own oscillator and receives BCLK and WS.
    i2s_std_config_t config = {
        .clk_cfg = { .sample_rate_hz = rate, .clk_src = I2S_CLK_SRC_APLL,
                     .mclk_multiple = mclk_multiple },
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG((i2s_data_bit_width_t)format.data_bits,
                                                       I2S_SLOT_MODE_STEREO),
        .gpio_cfg = { .mclk = I2S_GPIO_UNUSED, .bclk = FAKEPOD_I2S_BCLK,
                      .ws = FAKEPOD_I2S_LRCK, .dout = FAKEPOD_I2S_DOUT,
                      .din = I2S_GPIO_UNUSED },
    };
    config.slot_cfg.slot_bit_width = (i2s_slot_bit_width_t)format.slot_bits;
    config.slot_cfg.ws_width = format.slot_bits;
    err = i2s_channel_init_std_mode(tx, &config);
    if (err == ESP_OK) err = i2s_channel_enable(tx);
    if (err != ESP_OK) {
        (void)i2s_output_stop();
        return err;
    }

    active_format = format;
    active_mclk_multiple = mclk_multiple;
    active_rate = rate;
    uint32_t apll = 0;
    (void)esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_APLL, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &apll);
    ESP_LOGI(TAG, "PCM: Fs=%lu, bits=%u/%u, MCLK target=%lu, BCLK target=%lu, APLL=%lu, DMA=%ux%u",
             (unsigned long)rate, (unsigned)format.data_bits, (unsigned)format.slot_bits,
             (unsigned long)rate * (unsigned)mclk_multiple, (unsigned long)rate * 2U * format.slot_bits,
             (unsigned long)apll, (unsigned)channel.dma_desc_num, (unsigned)channel.dma_frame_num);
#if APP_DIAG_PCM_FEED
    memset(&perf, 0, sizeof(perf));
#endif
    return ESP_OK;
}

esp_err_t i2s_output_stream_start_32bit(uint32_t rate) { return start(rate, 0, pcm32, I2S_MCLK_MULTIPLE_256); }
esp_err_t i2s_output_stream_start_32bit_nsf(uint32_t rate) { return start(rate, 16, pcm32, I2S_MCLK_MULTIPLE_256); }
esp_err_t i2s_output_stream_start_32bit_video(uint32_t rate) { return start(rate, 8, pcm32, I2S_MCLK_MULTIPLE_256); }

esp_err_t i2s_output_stream_start_lite_pcm(uint32_t rate, PcmOutputFormat format)
{
    if (!pcm_output_format_valid(format)) return ESP_ERR_INVALID_ARG;
    const i2s_mclk_multiple_t mclk = rate == 48000 ? I2S_MCLK_MULTIPLE_512 : I2S_MCLK_MULTIPLE_256;
    return start(rate, 0, format, mclk);
}

static esp_err_t write_bytes(const void *pcm, size_t bytes, uint32_t timeout_ms)
{
#if APP_DIAG_PCM_FEED
    const int64_t begin = esp_timer_get_time();
    if (perf.window == 0) perf.window = begin;
    if (perf.last_end && begin - perf.last_end > perf.gap_max) perf.gap_max = begin - perf.last_end;
#endif

    const uint8_t *next = pcm;
    size_t remaining = bytes;
    unsigned stalls = 0;
    while (remaining != 0) {
        size_t written = 0;
        const esp_err_t err = i2s_channel_write(tx, next, remaining, &written, timeout_ms);
#if APP_DIAG_PCM_FEED
        if (err == ESP_ERR_TIMEOUT) ++perf.timeouts;
        if (written > 0 && written < remaining) ++perf.partial;
#endif
        if (err != ESP_OK && err != ESP_ERR_TIMEOUT) return err;
        if (written) {
            next += written;
            remaining -= written;
            stalls = 0;
        } else if (++stalls == 3) {
            ESP_LOGE(TAG, "DMA write stalled with %u bytes left", (unsigned)remaining);
            return ESP_ERR_TIMEOUT;
        }
    }

#if APP_DIAG_PCM_FEED
    const int64_t end = esp_timer_get_time();
    if (end - begin > perf.write_max) perf.write_max = end - begin;
    ++perf.calls;
    if (end - perf.window >= 5000000) {
        ESP_LOGI(TAG, "PCM_FEED_PERF: rate=%lu calls=%lu gap_max=%luus write_max=%luus timeouts=%lu partial=%lu",
                 (unsigned long)active_rate, (unsigned long)perf.calls, (unsigned long)perf.gap_max,
                 (unsigned long)perf.write_max, (unsigned long)perf.timeouts, (unsigned long)perf.partial);
        memset(&perf, 0, sizeof(perf));
    }
    perf.last_end = esp_timer_get_time();
#endif
    return ESP_OK;
}

esp_err_t i2s_output_stream_write_pcm32(const int32_t *pcm, size_t frames, uint32_t timeout_ms)
{
    if (pcm == NULL || frames == 0) return ESP_ERR_INVALID_ARG;
    if (frames > SIZE_MAX / PCM32_FRAME_BYTES) return ESP_ERR_INVALID_SIZE;
    if (active_rate == 0) return ESP_ERR_INVALID_STATE;
    if (active_format.data_bits == 32) return write_bytes(pcm, frames * PCM32_FRAME_BYTES, timeout_ms);

    // The engine always sends left-aligned PCM32. DMA needs packed little-endian samples.
    uint8_t packed[PCM24_DMA_FRAMES * 2 * 3];
    const unsigned sample_bytes = active_format.data_bits / 8;
    const unsigned padding_bits = 32 - active_format.data_bits;
    while (frames != 0) {
        const size_t chunk = frames > PCM24_DMA_FRAMES ? PCM24_DMA_FRAMES : frames;
        uint8_t *sample_out = packed;
        for (size_t i = 0; i < 2 * chunk; ++i) {
            const uint32_t sample = (uint32_t)*pcm++ >> padding_bits;
            *sample_out++ = (uint8_t)sample;
            *sample_out++ = (uint8_t)(sample >> 8);
            if (sample_bytes == 3) *sample_out++ = (uint8_t)(sample >> 16);
        }
        const esp_err_t err = write_bytes(packed, 2 * chunk * sample_bytes, timeout_ms);
        if (err != ESP_OK) return err;
        frames -= chunk;
    }
    return ESP_OK;
}

esp_err_t i2s_output_stream_write_silence(size_t frames, uint32_t timeout_ms)
{
    if (frames == 0) return ESP_OK;
    if (active_rate == 0) return ESP_ERR_INVALID_STATE;
    const unsigned bytes_per_frame = 2 * active_format.data_bits / 8;
    while (frames) {
        const size_t chunk = frames > SILENCE_FRAMES ? SILENCE_FRAMES : frames;
        const esp_err_t err = write_bytes(silence, chunk * bytes_per_frame, timeout_ms);
        if (err != ESP_OK) return err;
        frames -= chunk;
    }
    return ESP_OK;
}

esp_err_t i2s_output_stop(void)
{
    if (tx == NULL) return ESP_OK;
    if (active_rate != 0) {
        const esp_err_t err = i2s_channel_disable(tx);
        if (err != ESP_OK) return err;
        active_rate = 0;
    }
    const esp_err_t err = i2s_del_channel(tx);
    if (err == ESP_OK) tx = NULL;
    return err;
}

bool i2s_output_is_started(void) { return active_rate != 0; }
uint32_t i2s_output_sample_rate_hz(void) { return active_rate; }

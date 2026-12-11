#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "pcm_output_format.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t i2s_output_stream_start_32bit(uint32_t sample_rate_hz);
esp_err_t i2s_output_stream_start_32bit_nsf(uint32_t sample_rate_hz);
esp_err_t i2s_output_stream_start_32bit_video(uint32_t sample_rate_hz);
esp_err_t i2s_output_stream_start_lite_pcm(uint32_t sample_rate_hz, PcmOutputFormat format);

// PCM is signed, left-aligned in 32-bit words, interleaved left then right.
esp_err_t i2s_output_stream_write_pcm32(const int32_t *interleaved_stereo,
                                        size_t frames, uint32_t timeout_ms);
esp_err_t i2s_output_stream_write_silence(size_t frames, uint32_t timeout_ms);
esp_err_t i2s_output_stop(void);
bool i2s_output_is_started(void);
uint32_t i2s_output_sample_rate_hz(void);

#ifdef __cplusplus
}
#endif

#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "pcm_output_format.h"

enum class Cs43131OutputProfile : uint8_t {
    NormalHeadphones = 0,
    HighImpedance = 1,
    LineOut = 2,
};

esp_err_t cs43131_init();
bool cs43131_is_ready();
uint8_t cs43131_get_revision();
uint8_t cs43131_get_subrevision();
extern "C" bool cs43131_output_bypassed(void);

esp_err_t cs43131_read_reg(uint32_t address, uint8_t *value);
esp_err_t cs43131_write_reg(uint32_t address, uint8_t value);
esp_err_t cs43131_read_asp_status(uint8_t *status);

// The caller starts I2S and sends silence before enabling ASP and the headphone stage.
esp_err_t cs43131_prepare_pcm_playback_32bit(uint32_t sample_rate_hz);
esp_err_t cs43131_prepare_lite_playback(uint32_t sample_rate_hz, uint16_t bits_per_sample);
esp_err_t cs43131_prepare_lite_pcm(uint32_t sample_rate_hz, PcmOutputFormat format);
esp_err_t cs43131_enable_asp_input();
esp_err_t cs43131_prepare_headphone_playback(Cs43131OutputProfile profile);

// Supply zero PCM and mute before switching the output profile or powering down.
esp_err_t cs43131_switch_headphone_output_profile(Cs43131OutputProfile profile);
esp_err_t cs43131_power_down_headphone_playback();
esp_err_t cs43131_finish_pcm_playback();

esp_err_t cs43131_get_pcm_mute(bool *muted);
esp_err_t cs43131_set_pcm_mute(bool mute);
esp_err_t cs43131_set_pcm_volume_attenuation(uint8_t half_db_steps);

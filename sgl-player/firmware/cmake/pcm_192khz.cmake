# Apply SGL's local playback limits to build-local copies of the shared decoders.
set(flac_source "${reference_src}/audio/decoders/flac_decoder.cpp")
set(wav_source "${reference_src}/audio/decoders/wav_decoder.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${flac_source}" "${wav_source}")

file(READ "${flac_source}" flac_code)
set(old_flac_gate [=[    if (!audio_rate_profile_flac_enabled(decoder->sample_rate_hz)) {
        if (decoder->sample_rate_hz == 192000U) {
            ESP_LOGW(TAG,
                "192kHz FLAC 已按稳定性策略禁用：%ubit/%u声道；176.4kHz 及以下 FLAC 仍支持",
                static_cast<unsigned>(decoder->bits_per_sample),
                static_cast<unsigned>(decoder->channels));
        } else {
            ESP_LOGW(TAG, "当前 PCM 硬件档位不支持 FLAC=%luHz/%ubit/%u声道",
                static_cast<unsigned long>(decoder->sample_rate_hz),
                static_cast<unsigned>(decoder->bits_per_sample),
                static_cast<unsigned>(decoder->channels));
        }
        return ESP_ERR_NOT_SUPPORTED;
    }]=])
set(new_flac_gate [=[    const uint32_t sample_rate_hz = decoder->sample_rate_hz;
    const bool supports_192khz =
        sample_rate_hz == 192000U && audio_rate_profile_get(sample_rate_hz, nullptr);
    if (!audio_rate_profile_flac_enabled(sample_rate_hz) && !supports_192khz) {
        ESP_LOGW(TAG, "当前 PCM 硬件档位不支持 FLAC=%luHz/%ubit/%u声道",
            static_cast<unsigned long>(sample_rate_hz),
            static_cast<unsigned>(decoder->bits_per_sample),
            static_cast<unsigned>(decoder->channels));
        return ESP_ERR_NOT_SUPPORTED;
    }]=])
string(FIND "${flac_code}" "${old_flac_gate}" flac_gate)
if(flac_gate LESS 0)
    message(FATAL_ERROR "Cannot locate the FLAC sample-rate check in ${flac_source}")
endif()
string(REPLACE "${old_flac_gate}" "${new_flac_gate}" flac_code "${flac_code}")

file(READ "${wav_source}" wav_code)
set(old_wav_gate [=[// 与 audio_rate_profile.h 的 PCM 硬件档位一致：44.1/48/88.2/96kHz。
// 176.4k 与 192k 只留给 FLAC，WAV 不进入这两档，避免与 460x460 UI 并发时实时余量不足。
static bool wav_rate_supported(uint32_t sample_rate_hz)
{
    return sample_rate_hz == 44100U || sample_rate_hz == 48000U ||
        sample_rate_hz == 88200U || sample_rate_hz == 96000U;
}]=])
set(new_wav_gate [=[static bool wav_rate_supported(uint32_t sample_rate_hz)
{
    return sample_rate_hz == 44100U || sample_rate_hz == 48000U ||
        sample_rate_hz == 88200U || sample_rate_hz == 96000U ||
        sample_rate_hz == 192000U;
}]=])
string(FIND "${wav_code}" "${old_wav_gate}" wav_gate)
if(wav_gate LESS 0)
    message(FATAL_ERROR "Cannot locate the sample-rate check in ${wav_source}. Use the SGL WAV PCM patch in the reference checkout.")
endif()
string(REPLACE "${old_wav_gate}" "${new_wav_gate}" wav_code "${wav_code}")
string(REPLACE "要求44100/48000/88200/96000"
    "要求44100/48000/88200/96000/192000" wav_code "${wav_code}")

set(flac_overlay "${CMAKE_CURRENT_BINARY_DIR}/flac_decoder_192khz.cpp")
set(wav_overlay "${CMAKE_CURRENT_BINARY_DIR}/wav_decoder_192khz.cpp")
file(CONFIGURE OUTPUT "${flac_overlay}" CONTENT "${flac_code}" @ONLY)
file(CONFIGURE OUTPUT "${wav_overlay}" CONTENT "${wav_code}" @ONLY)
list(REMOVE_ITEM reference_sources "${flac_source}" "${wav_source}")
list(APPEND reference_sources "${flac_overlay}" "${wav_overlay}")

# Apply SGL's runtime settings to the shared AudioTask request handler.
function(replace_audio_source_text variable old new)
    string(FIND "${${variable}}" "${old}" position)
    if(position LESS 0)
        message(FATAL_ERROR "Cannot locate the playback hook in ${audio_source}: ${old}")
    endif()
    string(REPLACE "${old}" "${new}" updated "${${variable}}")
    set(${variable} "${updated}" PARENT_SCOPE)
endfunction()

set(audio_source "${reference_src}/audio/audio_service.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${audio_source}")
file(READ "${audio_source}" audio_code)

replace_audio_source_text(audio_code "#include \"audio_service.h\""
    "#include \"audio_service.h\"\n#include \"cs43131_playback_settings.h\"")

if(PLAYER_CS43131_LITE_PROFILE)
    replace_audio_source_text(audio_code "cs43131_prepare_pcm_playback_32bit(sample_rate_hz)"
        "cs43131_prepare_lite_playback(sample_rate_hz, bits_per_sample)")
endif()

if(PLAYER_LITE_PCM_ALIGNMENT)
    replace_audio_source_text(audio_code "    g_pipeline_clock_prepared = true;\n    esp_err_t ret = cs43131_"
        [=[    const bool lite_pcm = g_task_source == AudioPlaybackSource::Local &&
                          !video_i2s_profile && !nsf_i2s_profile && !cs43131_output_bypassed();
    const PcmOutputFormat format = pcm_output_lite_format(bits_per_sample);

    g_pipeline_clock_prepared = true;
    esp_err_t ret = lite_pcm ? cs43131_prepare_lite_pcm(sample_rate_hz, format) : cs43131_]=])
    replace_audio_source_text(audio_code "        ret = i2s_output_stream_start_32bit(sample_rate_hz);"
        [=[        ret = lite_pcm ? i2s_output_stream_start_lite_pcm(sample_rate_hz, format)
                       : i2s_output_stream_start_32bit(sample_rate_hz);]=])
    replace_audio_source_text(audio_code [=["I2S_START rate=%lu bclk=%lu",
        static_cast<unsigned long>(sample_rate_hz),
        static_cast<unsigned long>(sample_rate_hz * 64UL));]=]
        [=["I2S_START rate=%lu bclk=%lu",
        static_cast<unsigned long>(sample_rate_hz),
        static_cast<unsigned long>(sample_rate_hz) * (lite_pcm ? format.slot_bits * 2UL : 64UL));]=])
endif()

replace_audio_source_text(audio_code "    SetMute,\n"
    "    SetMute,\n    ApplyPlaybackSettings,\n")

replace_audio_source_text(audio_code "    bool mute = false;\n"
    "    bool mute = false;\n    cs43131_playback_settings_t playback_settings = {};\n")

replace_audio_source_text(audio_code
    "const uint8_t base_steps = audio_volume_percent_to_half_db_steps(g_task_volume_percent);"
    "const uint8_t base_steps = cs43131_playback_volume_to_half_db(g_task_volume_percent);")

replace_audio_source_text(audio_code
    "static void audio_task_handle_set_mute(AudioRequest *request)"
    [=[static void audio_task_handle_apply_playback_settings(AudioRequest *request)
{
    if (request == nullptr) return;
    g_task_last_request_id = request->request_id;

    const cs43131_playback_settings_t prev = cs43131_playback_get_active();
    cs43131_playback_settings_t next = request->playback_settings;
    cs43131_playback_sanitize(&next);
    cs43131_playback_set_active(&next);

    if (!g_pipeline_headphone_enabled) {
        audio_request_complete(request, true, ESP_OK);
        return;
    }

    const bool need_hp_switch =
        (prev.output_level != next.output_level) || (prev.amp_class != next.amp_class);
    const bool need_nos_seq =
        ((prev.dac_filter == PB_FILTER_NOS) != (next.dac_filter == PB_FILTER_NOS));
    const bool need_filter_reg =
        (prev.dac_filter != next.dac_filter) || (prev.high_pass != next.high_pass);
    const bool need_path1 =
        (prev.volume_ramp != next.volume_ramp) || (prev.auto_mute != next.auto_mute);
    const bool need_volume =
        (prev.balance_half_db != next.balance_half_db) ||
        (prev.volume_curve != next.volume_curve) ||
        (prev.min_volume != next.min_volume) ||
        (prev.max_volume != next.max_volume);

    esp_err_t ret = ESP_OK;
    if (need_hp_switch) {
        bool was_muted = true;
        ret = cs43131_get_pcm_mute(&was_muted);
        if (ret == ESP_OK) {
            ret = need_nos_seq
                ? cs43131_write_reg(0x090003, cs43131_playback_path_control_1_soft_muted())
                : cs43131_set_pcm_mute(true);
        }
        if (ret == ESP_OK && g_pipeline_i2s_started && i2s_output_is_started()) {
            const uint32_t settle_ms = need_nos_seq ? 150U : AUDIO_PCM_MUTE_SETTLE_MS;
            const size_t settle_frames = static_cast<size_t>(
                (static_cast<uint64_t>(g_task_sample_rate_hz > 0U ? g_task_sample_rate_hz : 48000U) *
                    settle_ms + 999ULL) / 1000ULL);
            ret = i2s_output_stream_write_silence(settle_frames, AUDIO_I2S_WRITE_TIMEOUT_MS);
        } else if (ret == ESP_OK && need_nos_seq) {
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        if (ret == ESP_OK) {
            ret = cs43131_switch_headphone_output_profile(audio_output_mode_to_cs43131(g_task_output_mode));
        }
        if (ret == ESP_OK) ret = audio_task_apply_user_volume();
        if (ret == ESP_OK && g_pipeline_i2s_started && i2s_output_is_started()) {
            ret = i2s_output_stream_write_silence(AUDIO_STREAM_FRAMES * 2U, AUDIO_I2S_WRITE_TIMEOUT_MS);
        }
        if (ret == ESP_OK) ret = cs43131_set_pcm_mute(was_muted);
    } else if (need_nos_seq) {
        /* DS1155F2 Section 5.9: pop-free NOS enable/disable sequence. */
        bool was_muted = true;
        ret = cs43131_get_pcm_mute(&was_muted);
        if (ret == ESP_OK) {
            ret = cs43131_write_reg(0x090003, cs43131_playback_path_control_1_soft_muted());
        }
        if (ret == ESP_OK && g_pipeline_i2s_started && i2s_output_is_started()) {
            const size_t settle_frames = static_cast<size_t>(
                (static_cast<uint64_t>(g_task_sample_rate_hz > 0U ? g_task_sample_rate_hz : 48000U) *
                    150ULL + 999ULL) / 1000ULL);
            ret = i2s_output_stream_write_silence(settle_frames, AUDIO_I2S_WRITE_TIMEOUT_MS);
        } else if (ret == ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        if (ret == ESP_OK) ret = cs43131_write_reg(0x090000, cs43131_playback_filter_reg());
        if (ret == ESP_OK && need_volume) ret = audio_task_apply_user_volume();
        if (ret == ESP_OK) ret = cs43131_set_pcm_mute(was_muted);
    } else {
        if (need_path1) {
            bool was_muted = true;
            ret = cs43131_get_pcm_mute(&was_muted);
            if (ret == ESP_OK) ret = cs43131_set_pcm_mute(was_muted);
        }
        if (ret == ESP_OK && need_filter_reg) {
            ret = cs43131_write_reg(0x090000, cs43131_playback_filter_reg());
        }
        if (ret == ESP_OK && need_volume) {
            ret = audio_task_apply_user_volume();
        }
    }

    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ApplyPlaybackSettings failed: %s", esp_err_to_name(ret));
    }
    audio_request_complete(request, ret == ESP_OK, ret);
}

static void audio_task_handle_set_mute(AudioRequest *request)]=])

replace_audio_source_text(audio_code [=[        case AudioCommandType::SetMute:
            audio_task_handle_set_mute(request);
            break;]=]
    [=[        case AudioCommandType::SetMute:
            audio_task_handle_set_mute(request);
            break;
        case AudioCommandType::ApplyPlaybackSettings:
            audio_task_handle_apply_playback_settings(request);
            break;]=])

replace_audio_source_text(audio_code "bool audio_service_set_mute(bool mute, bool wait)"
    [=[extern "C" bool audio_service_apply_playback_settings(
    const cs43131_playback_settings_t *settings, bool wait)
{
    if (settings == nullptr) return false;
    AudioRequest *request = audio_request_create(AudioCommandType::ApplyPlaybackSettings, wait);
    if (request == nullptr) return false;
    request->playback_settings = *settings;
    return audio_service_submit(request, wait);
}

bool audio_service_set_mute(bool mute, bool wait)]=])

set(audio_overlay "${CMAKE_CURRENT_BINARY_DIR}/audio_service_sgl.cpp")
file(CONFIGURE OUTPUT "${audio_overlay}" CONTENT "${audio_code}" @ONLY)
list(REMOVE_ITEM reference_sources "${audio_source}")
list(APPEND reference_sources "${audio_overlay}")

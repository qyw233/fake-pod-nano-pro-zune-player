set(player_dir "${CMAKE_CURRENT_LIST_DIR}/../..")
set(ui_dir "${player_dir}/demo")
set(asset_dir "${ui_dir}/assets")
set(sgl_dir "${player_dir}/sgl/source")
get_filename_component(default_fakepod "${CMAKE_CURRENT_LIST_DIR}/../../../../reference/FakePod_S31" ABSOLUTE)
set(SGL_FAKEPOD_DIR "${default_fakepod}" CACHE PATH "Authorized FakePod_S31 source checkout")
set(reference_src "${SGL_FAKEPOD_DIR}/src")
if(NOT EXISTS "${reference_src}/audio/audio_service.cpp")
    message(FATAL_ERROR "Set SGL_FAKEPOD_DIR to the FakePod_S31 source checkout")
endif()

# The shared checkout provides the board buses, audio engine and local catalog.
# SGL owns the DAC and I2S output drivers.
set(reference_sources
    drivers/i2c/i2c_bus.cpp
    drivers/power/axp2101.cpp
    drivers/storage/sdcard.cpp
    drivers/storage/storage_io.cpp
    audio/audio_service.cpp
    audio/audio_decode_workspace.cpp
    audio/audio_spectrum_snapshot.cpp
    audio/nsf_synth.cpp
    audio/decoders/pcm_decoder.cpp
    audio/decoders/mp3_decoder.cpp
    audio/decoders/flac_decoder.cpp
    audio/decoders/wav_decoder.cpp
    audio/decoders/opus_decoder.cpp
    audio/sources/audio_source.cpp
    audio/sources/sd_file_audio_source.cpp
    audio/sources/buffered_sd_audio_source.cpp
    audio/sources/buffered_http_audio_source.cpp
    audio/sources/avi_mp3_audio_source.cpp
    media/library/media_library.cpp
    media/library/media_index_store.cpp
    media/library/media_catalog_v2.cpp
    media/library/media_catalog_store_v2.cpp
    media/library/media_groups_v2.cpp
    media/library/media_probe.cpp
    media/library/media_metadata.cpp
    media/library/media_ogg_opus.cpp
    media/library/media_artwork.cpp)
list(TRANSFORM reference_sources PREPEND "${reference_src}/")

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set(catalog_source "${reference_src}/media/library/media_library.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${catalog_source}")
    file(READ "${catalog_source}" catalog_code)
    set(catalog_cached_loader [=[
esp_err_t local_media_library_load_cached()
{
    StorageSdLockGuard sd_lock;
    if (!sd_lock.locked()) return ESP_ERR_TIMEOUT;
    MediaCatalogSnapshotV2 snapshot = {};
    esp_err_t err = media_catalog_store_v2_load(&snapshot);
    if (err == ESP_OK) err = media_catalog_v2_publish(&snapshot.catalog, snapshot.index_crc32);
    media_catalog_store_v2_release(&snapshot);
    g_ready = err == ESP_OK;
    return err;
}
]=])
    set(catalog_overlay "${CMAKE_CURRENT_BINARY_DIR}/media_library_sgl.cpp")
    file(CONFIGURE OUTPUT "${catalog_overlay}" CONTENT "${catalog_code}\n${catalog_cached_loader}" @ONLY)
    list(REMOVE_ITEM reference_sources "${catalog_source}")
    list(APPEND reference_sources "${catalog_overlay}")
    if(PLAYER_PCM_192KHZ)
        include("${CMAKE_CURRENT_LIST_DIR}/../cmake/pcm_192khz.cmake")
    endif()

    include("${CMAKE_CURRENT_LIST_DIR}/../cmake/playback_settings.cmake")
endif()

file(GLOB sgl_sources
    "${sgl_dir}/core/*.c"
    "${sgl_dir}/draw/*.c"
    "${sgl_dir}/mm/lwmem/*.c")

set(demac_sources
    libdemac/decoder.c libdemac/entropy.c libdemac/predictor.c libdemac/crc.c
    libdemac/filter_16_11.c libdemac/filter_32_10.c libdemac/filter_64_11.c
    libdemac/filter_256_13.c libdemac/filter_1280_15.c)

idf_component_register(
    SRCS
        "main.c" "board.c" "panel.c" "touch.c" "corner_gesture.c" "flash_assets.c"
        "frame_probe.c" "display_accel.c"
        "local_player.cpp" "local_model.cpp" "local_media.cpp" "bluetooth_audio.cpp" "music_index.cpp"
        "cover_png.cpp" "usb_mode.cpp" "usb_audio.cpp"
        "audio_output/cs43131.cpp" "audio_output/i2s_output.c" "cs43131_playback_settings.cpp"
        "lyrics_encoding.cpp" "lyrics_parser.cpp"
        "ape_decoder.cpp"
        "${ui_dir}/app.c" "${ui_dir}/pages.c" "${ui_dir}/usb_pages.c" "${ui_dir}/ui.c" "${ui_dir}/ui_rgb888.c" "${ui_dir}/unicode_font.c"
        "${asset_dir}/fonts.c" "${asset_dir}/music_ui_fonts.c"
        "${sgl_dir}/widgets/canvas/sgl_canvas.c"
        ${sgl_sources}
        ${demac_sources}
        ${reference_sources}
    PRIV_INCLUDE_DIRS "." "audio_output" "${ui_dir}" "${asset_dir}" "${sgl_dir}" "${sgl_dir}/include"
        "${reference_src}" "${reference_src}/board" "${reference_src}/system"
        "${reference_src}/text"
        "${reference_src}/drivers/i2c" "${reference_src}/drivers/power"
        "${reference_src}/drivers/storage"
        "${reference_src}/audio" "${reference_src}/audio/decoders"
        "${reference_src}/media/library"
    PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_i2s
        esp_driver_sdmmc esp_driver_ppa esp_driver_jpeg esp_lcd esp_timer esp_psram esp_rom esp_pm esp_mm fatfs nvs_flash esp_http_client bt)

set_source_files_properties(${demac_sources} PROPERTIES
    COMPILE_OPTIONS "-O3;-fwrapv"
    COMPILE_DEFINITIONS SGL_DEMAC_PORTABLE=1)
set_source_files_properties("bluetooth_audio.cpp" PROPERTIES
    COMPILE_OPTIONS "-O3")

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    SGL_PLAYER_FLASH_ASSETS=1 SGL_PLAYER_LIVE_BACKEND=1 SGL_PLAYER_LOCAL_BACKEND=1)
if(NOT CONFIG_TINYUSB_MSC_ENABLED OR NOT CONFIG_TINYUSB_MSC_ASYNC_IO)
    message(FATAL_ERROR "Enable TinyUSB MSC and its async I/O in sdkconfig (see sdkconfig.defaults)")
endif()
# esp_tinyusb 3.0.1 includes the audio class sources and allows the application
# to supply its descriptor and endpoint configuration as TinyUSB definitions.
idf_component_get_property(player_tinyusb espressif__esp_tinyusb COMPONENT_LIB)
idf_component_get_property(player_tinyusb_dir espressif__esp_tinyusb COMPONENT_DIR)
target_compile_definitions(${player_tinyusb} PUBLIC
    CFG_TUD_AUDIO=1 CFG_TUD_AUDIO_ENABLE_EP_OUT=1 CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP=1
    CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX=582 CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ=4092)
# TinyUSB defines the weak START STOP callback in the MSC class translation
# unit. Override it directly, leaving the managed SDMMC backend intact.
set_property(SOURCE "${player_tinyusb_dir}/tinyusb_msc.c" TARGET_DIRECTORY ${player_tinyusb}
    APPEND PROPERTY COMPILE_DEFINITIONS tud_msc_start_stop_cb=tinyusb_default_start_stop_cb)
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=tud_msc_test_unit_ready_cb"
    "-Wl,--wrap=tud_msc_read10_cb"
    "-Wl,--wrap=tud_msc_write10_cb")
if((PLAYER_CS43131_HIGH_VOLTAGE OR PLAYER_CS43131_LITE_PROFILE) AND
   NOT (PLAYER_CS43131_LITE_PROFILE AND PLAYER_CS43131_LITE_LOW_VOLTAGE))
    set_property(SOURCE "cs43131_playback_settings.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
        SGL_PLAYER_DEFAULT_HIGH_VOLTAGE=1)
endif()
if(PLAYER_CS43131_LITE_PROFILE)
    set_property(SOURCE "cs43131_playback_settings.cpp" "audio_output/cs43131.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
        SGL_PLAYER_CS43131_LITE_DEFAULTS=1)
endif()
if(PLAYER_TF_FONTS)
    target_sources(${COMPONENT_LIB} PRIVATE tf_font.cpp)
    set_property(SOURCE "main.c" "local_player.cpp" "${ui_dir}/unicode_font.c"
        APPEND PROPERTY COMPILE_DEFINITIONS SGL_PLAYER_TF_FONTS=1)
endif()
if(PLAYER_DIAG_LCD_40MHZ)
    set_property(SOURCE "panel.c" APPEND PROPERTY COMPILE_DEFINITIONS SGL_PLAYER_DIAG_LCD_40MHZ=1)
endif()
if(PLAYER_DIAG_LYRIC_PAD_LEFT)
    set_property(SOURCE "${ui_dir}/pages.c" APPEND PROPERTY COMPILE_DEFINITIONS
        SGL_PLAYER_DIAG_LYRIC_PAD_LEFT=1)
endif()
if(PLAYER_DIAG_LYRIC_LEFT_EDGE)
    set_property(SOURCE "${ui_dir}/pages.c" APPEND PROPERTY COMPILE_DEFINITIONS
        SGL_PLAYER_DIAG_LYRIC_LEFT_EDGE=1)
endif()
if(PLAYER_DIAG_LYRIC_CLOCK_40MHZ)
    set_property(SOURCE "panel.c" APPEND PROPERTY COMPILE_DEFINITIONS
        SGL_PLAYER_DIAG_LYRIC_CLOCK_40MHZ=1)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=spi_device_polling_transmit")
endif()
foreach(display_option PPA_LYRICS PPA_SCRIMS PPA_COVER_SCALE FULL_LYRIC_BACKDROP)
    option(PLAYER_DEFAULT_${display_option} "Default player display option: ${display_option}" OFF)
    set_property(SOURCE "display_accel.c" APPEND PROPERTY COMPILE_DEFINITIONS
        PLAYER_DEFAULT_${display_option}=$<BOOL:${PLAYER_DEFAULT_${display_option}}>)
endforeach()
set_property(SOURCE "local_media.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    PLAYER_DEFAULT_PPA_COVER_SCALE=$<BOOL:${PLAYER_DEFAULT_PPA_COVER_SCALE}>)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-error=class-memaccess>
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-error=stringop-truncation>)
target_link_options(${COMPONENT_LIB} INTERFACE
    "-Wl,--wrap=i2s_output_stream_write_pcm32"
    "-Wl,--wrap=i2s_output_stream_start_32bit"
    "-Wl,--wrap=i2s_output_stream_write_silence"
    "-Wl,--wrap=i2s_output_stop"
    "-Wl,--wrap=i2s_output_is_started"
    "-Wl,--wrap=i2s_output_sample_rate_hz"
    "-Wl,--wrap=_Z27audio_decode_workspace_trimP20AudioDecodeWorkspacejj")

option(PLAYER_BT_TX_DIAGNOSTICS "Log A2DP source timing and transport counters" OFF)
if(PLAYER_BT_TX_DIAGNOSTICS)
    idf_component_get_property(bt_dir bt COMPONENT_DIR)
    target_sources(${COMPONENT_LIB} PRIVATE bluetooth_tx_probe.cpp)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE SGL_BT_TX_DIAGNOSTICS=1)
    target_include_directories(${COMPONENT_LIB} PRIVATE
        "${bt_dir}/common/include"
        "${bt_dir}/common/osi/include"
        "${bt_dir}/host/bluedroid/stack/include")
    target_link_options(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=bta_av_ci_src_data_ready"
        "-Wl,--wrap=btc_a2dp_source_audio_readbuf"
        "-Wl,--wrap=AVDT_WriteReqOpt"
        "-Wl,--wrap=L2CA_FlushChannel"
        "-Wl,--wrap=bta_av_co_audio_drop"
        "-Wl,--wrap=hci_host_send_packet"
        "-Wl,--wrap=l2c_link_process_num_completed_pkts")
endif()

# The desktop's generated asset table is also the manifest for the embedded files.
set(asset_manifest "${asset_dir}/asset_table.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${asset_manifest}")
file(STRINGS "${asset_manifest}" entries REGEX "^    \\[ASSET_HOME_")
set(bits_source "${CMAKE_CURRENT_BINARY_DIR}/flash_bits.S")
set(index_header "${CMAKE_CURRENT_BINARY_DIR}/flash_index.inc")
set(bits ".section .rodata.sgl_player_assets,\"a\"\n")
set(index "")
set(asset_files "")
foreach(entry IN LISTS entries)
    if(NOT entry MATCHES "\\[(ASSET_[A-Z0-9_]+)\\] = \\{ \"([a-z0-9_.]+)\", ([0-9]+), ([0-9]+) \\},$")
        message(FATAL_ERROR "Invalid RGB565 asset entry: ${entry}")
    endif()
    set(id "${CMAKE_MATCH_1}")
    set(filename "${CMAKE_MATCH_2}")
    set(width "${CMAKE_MATCH_3}")
    set(height "${CMAKE_MATCH_4}")
    set(path "${asset_dir}/${filename}")
    get_filename_component(stem "${filename}" NAME_WE)
    set(rgb888_low_path "${asset_dir}/${stem}_rgb888_low.bin")
    file(SIZE "${path}" size)
    file(SIZE "${rgb888_low_path}" low_size)
    math(EXPR expected_size "${width} * ${height} * 2")
    if(NOT size EQUAL expected_size)
        message(FATAL_ERROR "${filename}: expected ${expected_size} bytes, got ${size}")
    endif()
    math(EXPR expected_low_size "${width} * ${height}")
    if(NOT low_size EQUAL expected_low_size)
        message(FATAL_ERROR "${stem}_rgb888_low.bin: expected ${expected_low_size} bytes, got ${low_size}")
    endif()
    list(APPEND asset_files "${path}" "${rgb888_low_path}")
    string(APPEND bits ".balign 4\n.global sgl_bits_${id}\nsgl_bits_${id}:\n.incbin \"${path}\"\n")
    string(APPEND bits ".balign 4\n.global sgl_low_${id}\nsgl_low_${id}:\n.incbin \"${rgb888_low_path}\"\n")
    string(APPEND index "FLASH_ASSET(${id}, ${width}, ${height})\n")
endforeach()
set(unicode_outlines "${asset_dir}/unicode_outlines.bin")
if(PLAYER_TF_FONTS)
    set(font_splitter "${player_dir}/../tools/split_tf_font.py")
    set(font_prefix "${CMAKE_CURRENT_BINARY_DIR}/unicode_prefix.bin")
    add_custom_command(
        OUTPUT "${font_prefix}"
        COMMAND "${PYTHON}" "${font_splitter}" "${unicode_outlines}" "${font_prefix}"
        DEPENDS "${font_splitter}" "${unicode_outlines}"
        VERBATIM)
    add_custom_target(sgl_unicode_prefix DEPENDS "${font_prefix}")
    add_dependencies(${COMPONENT_LIB} sgl_unicode_prefix)
    set(unicode_outlines "${font_prefix}")
endif()
list(APPEND asset_files "${unicode_outlines}")
string(APPEND bits ".balign 4\n.global sgl_unicode_start\nsgl_unicode_start:\n.incbin \"${unicode_outlines}\"\n.global sgl_unicode_end\nsgl_unicode_end:\n")
file(CONFIGURE OUTPUT "${bits_source}" CONTENT "@bits@" @ONLY)
file(CONFIGURE OUTPUT "${index_header}" CONTENT "@index@" @ONLY)
set_source_files_properties("${bits_source}" PROPERTIES OBJECT_DEPENDS "${asset_files}")
target_sources(${COMPONENT_LIB} PRIVATE "${bits_source}")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

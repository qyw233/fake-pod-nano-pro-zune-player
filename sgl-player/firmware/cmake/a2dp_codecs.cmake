set(PLAYER_CODEC_FORK "G:/esp32-s31/reference/ESP32-S31-A2DP-Codecs"
    CACHE PATH "Local checkout of WillyBilly06/ESP32-S31-A2DP-Codecs at 71071a7")
set(codec_host "${PLAYER_CODEC_FORK}/esp-idf-v6.1-codecs/components/bt/host/bluedroid")
if(NOT EXISTS "${codec_host}/stack/a2dp/a2dp_vendor_ldacbt_decoder.c")
    message(FATAL_ERROR "Set PLAYER_CODEC_FORK to the S31 codec checkout or set PLAYER_BT_HIRES_RX=OFF.")
endif()

# Build the experimental host with the controller and binary libraries from the installed SDK.
set(codec_bt "${CMAKE_BINARY_DIR}/a2dp_components/bt")
if(NOT EXISTS "${codec_bt}/CMakeLists.txt")
    file(COPY "$ENV{IDF_PATH}/components/bt/" DESTINATION "${codec_bt}")
    file(COPY "${codec_host}/" DESTINATION "${codec_bt}/host/bluedroid")
endif()

file(READ "$ENV{IDF_PATH}/components/bt/Kconfig" bt_kconfig)
string(REPLACE [=[source "$IDF_PATH/components/bt/host/bluedroid/Kconfig.in"]=]
    [=[rsource "host/bluedroid/Kconfig.in"]=] bt_kconfig "${bt_kconfig}")
file(CONFIGURE OUTPUT "${codec_bt}/Kconfig" CONTENT "${bt_kconfig}" @ONLY)

set(codec_api "host/bluedroid/api/include/api/esp_a2dp_api.h")
file(READ "${codec_host}/api/include/api/esp_a2dp_api.h" a2dp_header)
# The public event's stock CIE fits SBC but not an LDAC or aptX HD CIE.
string(REPLACE "        esp_a2d_cie_sbc_t   sbc_info;"
    "        uint8_t vendor_info[16];\n        esp_a2d_cie_sbc_t   sbc_info;" a2dp_header "${a2dp_header}")
file(CONFIGURE OUTPUT "${codec_bt}/${codec_api}" CONTENT "${a2dp_header}" @ONLY)

set(codec_events "host/bluedroid/btc/profile/std/a2dp/btc_av.c")
file(READ "${codec_host}/btc/profile/std/a2dp/btc_av.c" a2dp_events)
string(REPLACE
    "size_t len = (p_data->codec_info[0] + 1) - AVDT_CODEC_HEADER_SIZE;\n            len = len < (AVDT_CODEC_SIZE - AVDT_CODEC_HEADER_SIZE) ?\n                  len : (AVDT_CODEC_SIZE - AVDT_CODEC_HEADER_SIZE);"
    "size_t total = p_data->codec_info[0] + 1U;\n            if (total < AVDT_CODEC_HEADER_SIZE || total > AVDT_CODEC_SIZE) return;\n            size_t len = total - AVDT_CODEC_HEADER_SIZE;\n            if (len > sizeof(arg.mcc.cie)) len = sizeof(arg.mcc.cie);"
    a2dp_events "${a2dp_events}")
file(CONFIGURE OUTPUT "${codec_bt}/${codec_events}" CONTENT "${a2dp_events}" @ONLY)

# The installed OSI API adds an explicit PSRAM-stack argument.
foreach(task_src IN ITEMS btc/profile/std/a2dp/btc_a2dp_sink.c hci/hci_layer.c stack/btu/btu_init.c)
    file(READ "${codec_host}/${task_src}" bt_task)
    string(REPLACE "workqueue_len);" "workqueue_len, false);" bt_task "${bt_task}")
    file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${task_src}" CONTENT "${bt_task}" @ONLY)
endforeach()

# This is a binary SCMS-T information element; GCC 15 requires explicit bytes.
file(READ "${codec_host}/btc/profile/std/a2dp/bta_av_co.c" a2dp_callout)
string(REPLACE [=["\x02\x02\x00"]=] "{0x02, 0x02, 0x00}" a2dp_callout "${a2dp_callout}")
file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/btc/profile/std/a2dp/bta_av_co.c"
    CONTENT "${a2dp_callout}" @ONLY)

# Match 6.1.1's terminated copies into the BD_NAME discovery fields.
set(dm_src "bta/dm/bta_dm_act.c")
file(READ "${codec_host}/${dm_src}" bt_dm)
foreach(name_field IN ITEMS "result.disc_ble_res.bd_name" "p_msg->disc_result.result.disc_res.bd_name")
    string(REPLACE "BCM_STRNCPY_S((char *)${name_field}, bta_dm_get_remname(), BD_NAME_LEN)"
        "strlcpy((char *)${name_field}, bta_dm_get_remname(), BD_NAME_LEN + 1)" bt_dm "${bt_dm}")
    string(REPLACE "BCM_STRNCPY_S((char *)${name_field},bta_dm_get_remname(), BD_NAME_LEN)"
        "strlcpy((char *)${name_field}, bta_dm_get_remname(), BD_NAME_LEN + 1)" bt_dm "${bt_dm}")
endforeach()
string(REPLACE
    "BCM_STRNCPY_S((char *)p_msg->result.disc_res.bd_name, (char *)p_remote_name->remote_bd_name, BD_NAME_LEN)"
    "strlcpy((char *)p_msg->result.disc_res.bd_name, (char *)p_remote_name->remote_bd_name, BD_NAME_LEN + 1)"
    bt_dm "${bt_dm}")
file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${dm_src}" CONTENT "${bt_dm}" @ONLY)

set(ldac_src "external/libldac-dec/src")
# RISC-V plain char is unsigned, but -1 is a sentinel in this table.
file(READ "${codec_host}/${ldac_src}/tables_ldac.o.c" ldac_tables)
string(REPLACE "const char gaa_nlnn_shift_ldac" "const signed char gaa_nlnn_shift_ldac"
    ldac_tables "${ldac_tables}")
file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${ldac_src}/tables_ldac.o.c"
    CONTENT "${ldac_tables}" @ONLY)

file(READ "${codec_host}/${ldac_src}/unpack_ldac.o.c" ldac_unpack)
string(REPLACE "(-1 <<" "(~0U <<" ldac_unpack "${ldac_unpack}")
file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${ldac_src}/unpack_ldac.o.c"
    CONTENT "${ldac_unpack}" @ONLY)

# The Helix scalar C implementation also works on S31's RISC-V cores.
foreach(aac_header IN ITEMS assembly.h aacdec.h)
    set(aac_src "external/libaac-lc/libhelix_aac/${aac_header}")
    file(READ "${codec_host}/${aac_src}" aac_code)
    string(REPLACE "#elif defined(ARDUINO) || defined(ESP32)" "#elif defined(__riscv) || defined(ARDUINO) || defined(ESP32)"
        aac_code "${aac_code}")
    file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${aac_src}" CONTENT "${aac_code}" @ONLY)
endforeach()

set(aac_sink "stack/a2dp/a2dp_aac_decoder_custom.c")
file(READ "${codec_host}/${aac_sink}" aac_source)
string(FIND "${aac_source}" "aac_decoder_deinit(s_decoder.decoder);" aac_has_deinit)
if(aac_has_deinit EQUAL -1)
    string(REPLACE "        heap_caps_free(s_decoder.decoder);" "        aac_decoder_deinit(s_decoder.decoder);\n        heap_caps_free(s_decoder.decoder);"
        aac_source "${aac_source}")
endif()
string(REPLACE [=[ESP_LOGI(TAG, "Packet]=] [=[ESP_LOGD(TAG, "Packet]=] aac_source "${aac_source}")
string(REPLACE [=[ESP_LOGI(TAG, "PCM[]=] [=[ESP_LOGD(TAG, "PCM[]=] aac_source "${aac_source}")
file(CONFIGURE OUTPUT "${codec_bt}/host/bluedroid/${aac_sink}" CONTENT "${aac_source}" @ONLY)

list(APPEND EXTRA_COMPONENT_DIRS "${codec_bt}")
if(NOT SDKCONFIG_DEFAULTS)
    set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.defaults")
endif()
list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.a2dp-codecs.defaults")

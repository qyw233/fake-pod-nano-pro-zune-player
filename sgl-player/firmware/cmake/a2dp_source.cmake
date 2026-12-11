# Compile the fixes against the selected Bluedroid host (stock IDF or codec fork).
idf_component_get_property(bt_dir bt COMPONENT_DIR)
idf_component_get_property(bt_target bt COMPONENT_LIB)
get_target_property(bt_sources ${bt_target} SOURCES)

function(replace_bt_text original replacement)
    string(FIND "${bt_text}" "${original}" pos)
    if(pos EQUAL -1)
        message(FATAL_ERROR "Expected Bluedroid code missing in ${source}: ${original}")
    endif()
    string(REPLACE "${original}" "${replacement}" updated "${bt_text}")
    set(bt_text "${updated}" PARENT_SCOPE)
endfunction()

foreach(name IN ITEMS btc/profile/std/a2dp/btc_a2dp_source.c stack/l2cap/l2c_link.c)
    set(source "${bt_dir}/host/bluedroid/${name}")
    if(NOT source IN_LIST bt_sources)
        message(FATAL_ERROR "Expected Bluedroid source missing from ${bt_target}: ${source}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" bt_text)
    if(name STREQUAL "btc/profile/std/a2dp/btc_a2dp_source.c")
        # Keep the entire backlog until the queue and per-tick limits have been applied.
        replace_bt_text("static UINT8 btc_get_num_aa_frame(void)\n{\n    UINT8 result"
                        "static UINT8 btc_get_num_aa_frame(void)\n{\n    UINT32 result")
        # A long tick can also overflow the byte-rate product before the division.
        replace_bt_text("us_this_tick / (BTC_MEDIA_TIME_TICK_MS * 1000)"
                        "(UINT64)us_this_tick / (BTC_MEDIA_TIME_TICK_MS * 1000)")
    else()
        # Deferring a recursive send until the next controller completion is normal.
        replace_bt_text([=[L2CAP_TRACE_ERROR("l2cab is_cong_cback_context")]=]
                        [=[L2CAP_TRACE_DEBUG("deferred send in congestion callback")]=])
    endif()
    set(patched "${CMAKE_CURRENT_BINARY_DIR}/sgl_bluedroid/${name}")
    file(CONFIGURE OUTPUT "${patched}" CONTENT "${bt_text}" @ONLY)
    list(REMOVE_ITEM bt_sources "${source}")
    list(APPEND bt_sources "${patched}")
endforeach()

set(freeaptx_src "${bt_dir}/host/bluedroid/external/libfreeaptx/main/freeaptx.c")
if(freeaptx_src IN_LIST bt_sources)
    set(source "${freeaptx_src}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" bt_text)
    replace_bt_text("#include <freeaptx.h>"
                    "#include <freeaptx.h>\n#define APTX_IRAM __attribute__((section(\".iram1.aptx\")))\n#define APTX_DRAM __attribute__((section(\".dram1.aptx\")))")
    # Place hot aptX HD tables and QMF filter coefficients in DRAM to avoid Flash D-Cache stalls.
    foreach(tbl IN ITEMS
        "int32_t hd_quantize_intervals_LF[257]"
        "int32_t hd_invert_quantize_dither_factors_LF[257]"
        "int32_t hd_quantize_dither_factors_LF[256]"
        "int16_t hd_quantize_factor_select_offset_LF[257]"
        "int32_t hd_quantize_intervals_MLF[33]"
        "int32_t hd_invert_quantize_dither_factors_MLF[33]"
        "int32_t hd_quantize_dither_factors_MLF[32]"
        "int16_t hd_quantize_factor_select_offset_MLF[33]"
        "int32_t hd_quantize_intervals_MHF[9]"
        "int32_t hd_invert_quantize_dither_factors_MHF[9]"
        "int32_t hd_quantize_dither_factors_MHF[8]"
        "int16_t hd_quantize_factor_select_offset_MHF[9]"
        "int32_t hd_quantize_intervals_HF[17]"
        "int32_t hd_invert_quantize_dither_factors_HF[17]"
        "int32_t hd_quantize_dither_factors_HF[16]"
        "int16_t hd_quantize_factor_select_offset_HF[17]"
        "struct aptx_tables all_tables[2][NB_SUBBANDS]"
        "int16_t quantization_factors[32]"
        "int32_t aptx_qmf_outer_coeffs[NB_FILTERS][FILTER_TAPS]"
        "int32_t aptx_qmf_inner_coeffs[NB_FILTERS][FILTER_TAPS]")
        replace_bt_text("static const ${tbl} = {" "static const APTX_DRAM ${tbl} = {")
    endforeach()
    # Place hot aptX encode functions in IRAM to avoid 16 KB L1 I-Cache thrashing over DIO Flash.
    foreach(fn IN ITEMS
        "void aptx_generate_dither("
        "void aptx_qmf_tree_analysis("
        "void aptx_quantize_difference("
        "void aptx_encode_channel("
        "void aptx_invert_quantization("
        "void aptx_prediction_filtering("
        "void aptx_process_subband("
        "void aptx_invert_quantize_and_prediction("
        "void aptx_insert_sync("
        "void aptx_encode_samples(")
        replace_bt_text("static ${fn}" "static APTX_IRAM ${fn}")
    endforeach()
    replace_bt_text("size_t aptx_encode(struct aptx_context *ctx,"
                    "APTX_IRAM size_t aptx_encode(struct aptx_context *ctx,")
    # Bit-exact scalar speedups: hoist bin-search target, replace % order with branch, remove srd*srd0 multiply.
    replace_bt_text("    for (i = nb_intervals >> 1; i > 0; i >>= 1)\n        if ((int64_t)factor * (int64_t)intervals[idx + i] <= ((int64_t)value << 24))"
                    "    const int64_t target = (int64_t)value << 24;\n    for (i = nb_intervals >> 1; i > 0; i >>= 1)\n        if ((int64_t)factor * (int64_t)intervals[idx + i] <= target)")
    replace_bt_text("    prediction->pos = p = (p + 1) % order;"
                    "    if (++p == order) p = 0;\n    prediction->pos = p;")
    replace_bt_text("    int32_t reconstructed_sample, predictor, srd0, srd;"
                    "    int32_t reconstructed_sample, predictor, srd0;")
    replace_bt_text("        srd = (reconstructed_differences[-i-1] >> 31) | 1;\n        prediction->d_weight[i] -= rshift32(prediction->d_weight[i] - srd*srd0, 8);"
                    "        const int32_t mask = reconstructed_differences[-i-1] >> 31;\n        const int32_t delta = (srd0 ^ mask) - mask;\n        prediction->d_weight[i] -= rshift32(prediction->d_weight[i] - delta, 8);")
    set(patched "${CMAKE_CURRENT_BINARY_DIR}/sgl_bluedroid/external/libfreeaptx/main/freeaptx.c")
    file(CONFIGURE OUTPUT "${patched}" CONTENT "${bt_text}" @ONLY)
    list(REMOVE_ITEM bt_sources "${source}")
    list(APPEND bt_sources "${patched}")
    # -O3 without -funroll-loops keeps hot encode code compact in IRAM without stack-spill bloat.
    set_source_files_properties("${patched}" TARGET_DIRECTORY ${bt_target} PROPERTIES
        COMPILE_OPTIONS "-O3")
endif()
set_property(TARGET ${bt_target} PROPERTY SOURCES "${bt_sources}")

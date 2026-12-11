#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t data_bits;
    uint8_t slot_bits;
} PcmOutputFormat;

static inline bool pcm_output_format_valid(PcmOutputFormat format)
{
    return (format.data_bits == 16 && format.slot_bits == 16) ||
           ((format.data_bits == 24 || format.data_bits == 32) && format.slot_bits == 32);
}

static inline PcmOutputFormat pcm_output_lite_format(uint16_t source_bits)
{
    if (source_bits != 0 && source_bits <= 16) {
        const PcmOutputFormat format = {16, 16};
        return format;
    }
    if (source_bits > 16 && source_bits <= 24) {
        const PcmOutputFormat format = {24, 32};
        return format;
    }
    const PcmOutputFormat format = {32, 32};
    return format;
}

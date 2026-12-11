#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"

struct AudioSource;
struct MediaTechnicalInfo;
struct ApeState;

struct ApeDecoder
{
    ApeState *state = nullptr;
    uint32_t sample_rate_hz = 0;
    uint16_t channels = 0;
    uint16_t bits_per_sample = 0;
    uint64_t total_frames = 0;
    uint64_t frames_read = 0;
};

esp_err_t ape_probe_open_file(FILE *file, uint64_t size, MediaTechnicalInfo *info);
esp_err_t ape_decoder_open(ApeDecoder *decoder, AudioSource *source);
esp_err_t ape_decoder_read_pcm32(ApeDecoder *decoder, int32_t *out, size_t capacity, size_t *frames);
esp_err_t ape_decoder_seek_frame(ApeDecoder *decoder, uint64_t target, uint64_t *offset);
void ape_decoder_close(ApeDecoder *decoder);

#pragma once

#include <stddef.h>
#include <stdint.h>
#include "cover_format.h"

// Decode a PNG image in memory directly into a center-cropped square RGB565 LE or RGB888 buffer
// of side <= limit. Uses streaming row-by-row inflate so large PNGs never allocate a
// full RGBA framebuffer. Returns a heap_caps_malloc/malloc buffer (caller frees).
uint8_t *cover_decode_png(const uint8_t *data, size_t size, int limit,
                          cover_pixel_format_t format, uint16_t *out_side);

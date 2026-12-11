#pragma once

#include <stdint.h>

/* One byte per home bitmap pixel. Bits 7:5, 4:3 and 2:0 extend R, G and B. */
const uint8_t *assets_home_rgb888_low_bits(int id);

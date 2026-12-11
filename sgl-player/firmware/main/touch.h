#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool down;
    int x, y;
} touch_sample_t;

esp_err_t touch_init(void);
bool touch_read(touch_sample_t *sample);
void touch_dispatch(uint32_t now_ms, const touch_sample_t *sample);
void touch_cancel(void);

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "touch.h"

typedef enum {
    CORNER_NONE, CORNER_TOP_LEFT, CORNER_TOP_RIGHT, CORNER_BOTTOM_LEFT, CORNER_BOTTOM_RIGHT,
} corner_id_t;

enum {
    CORNER_COUNT = 4,
    CORNER_ACTIVE_COUNT = 3,
    CORNER_SAMPLE_COUNT = 3,
    CORNER_RADIUS_PX = 76,
    CORNER_RADIUS_MIN_PX = 44,
    CORNER_RADIUS_MAX_PX = 168,
};

typedef struct {
    uint8_t enabled, trained;
    uint16_t threshold_mg;
    uint16_t max_gap_ms[CORNER_ACTIVE_COUNT];
    uint8_t radius_px[CORNER_COUNT];
} corner_profile_t;

void corner_gesture_init(bool touch_ready);
bool corner_gesture_available(void);
bool corner_gesture_enabled(void);
bool corner_gesture_trained(void);
void corner_gesture_toggle(void);
void corner_gesture_start_learning(void);
bool corner_gesture_learning_done(void);
unsigned corner_gesture_samples(corner_id_t corner);
int corner_gesture_radius(corner_id_t corner);
void corner_gesture_set_radius(corner_id_t corner, int radius);
uint32_t corner_gesture_revision(void);

// Set the acquisition mode and sample the accelerometer when needed.
void corner_gesture_tick(uint32_t now, bool screen_off, bool learning);
bool corner_gesture_waiting_for_touch(void);
corner_id_t corner_gesture_touch(uint32_t now, const touch_sample_t *sample);

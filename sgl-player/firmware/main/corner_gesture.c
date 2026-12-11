#include "corner_gesture.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "local_player.h"
#include "ui.h"

enum {
    ACCEL_POLL_MS = 5,
    ACCEL_SETTLE_MS = 55,
    TRAINING_THRESHOLD_MG = 65,
    MIN_GAP_MS = 65,
    MAX_GAP_MS = 700,
    MAX_TOUCH_MS = 155,
    TOUCH_SLOP = 32,
    FIRST_PEAK_MS = 35,
};

typedef enum { IDLE, SCREEN_OFF, LEARNING } gesture_mode_t;

typedef struct {
    uint16_t peak_mg, gap_ms;
} tap_pair_t;

static const char *TAG = "corner";
static corner_profile_t profile;
static bool available;
static bool learning_done;
static unsigned sample_counts[CORNER_ACTIVE_COUNT];
static tap_pair_t samples[CORNER_ACTIVE_COUNT][CORNER_SAMPLE_COUNT];
static uint32_t revision;

static gesture_mode_t mode;
static uint32_t mode_started, last_poll, last_pair;
static bool have_previous, have_pair, armed, released, second_down;
static int16_t previous_accel[3];
static uint32_t first_at, second_at;
static tap_pair_t pair;
static int second_x, second_y;
static corner_id_t second_corner;

static int maximum(int a, int b) { return a > b ? a : b; }
static int clamp(int value, int lower, int upper)
{
    return value < lower ? lower : value > upper ? upper : value;
}

static corner_id_t locate(int x, int y)
{
    if ((unsigned)x >= SCR_W || (unsigned)y >= SCR_H) return CORNER_NONE;
    const bool right = x >= SCR_W / 2;
    const bool bottom = y >= SCR_H / 2;
    const int dx = right ? SCR_W - 1 - x : x;
    const int dy = bottom ? SCR_H - 1 - y : y;
    const corner_id_t corner = (corner_id_t)(CORNER_TOP_LEFT + right + bottom * 2);
    const int radius = corner_gesture_radius(corner);
    return dx * dx + dy * dy <= radius * radius ? corner : CORNER_NONE;
}

static bool profile_valid(void)
{
    if (!profile.trained || profile.threshold_mg < 45 || profile.threshold_mg > 1500) return false;
    for (unsigned i = 0; i < CORNER_ACTIVE_COUNT; ++i) {
        if (profile.max_gap_ms[i] < 230 || profile.max_gap_ms[i] > MAX_GAP_MS) return false;
    }
    return true;
}

void corner_gesture_init(bool touch_ready)
{
    local_corner_profile_load(&profile);
    if (!profile_valid()) {
        profile.trained = profile.enabled = 0;
        profile.threshold_mg = 0;
        memset(profile.max_gap_ms, 0, sizeof(profile.max_gap_ms));
    }
    available = touch_ready && local_corner_imu_init();
}

bool corner_gesture_available(void) { return available; }
bool corner_gesture_enabled(void) { return profile.enabled != 0; }
bool corner_gesture_trained(void) { return profile.trained != 0; }
bool corner_gesture_learning_done(void) { return learning_done; }
uint32_t corner_gesture_revision(void) { return revision; }

int corner_gesture_radius(corner_id_t corner)
{
    if (corner < CORNER_TOP_LEFT || corner > CORNER_BOTTOM_RIGHT) return CORNER_RADIUS_PX;
    const int saved = profile.radius_px[corner - CORNER_TOP_LEFT];
    return saved >= CORNER_RADIUS_MIN_PX && saved <= CORNER_RADIUS_MAX_PX ? saved : CORNER_RADIUS_PX;
}

void corner_gesture_set_radius(corner_id_t corner, int radius)
{
    if (corner < CORNER_TOP_LEFT || corner > CORNER_BOTTOM_RIGHT) return;
    radius = clamp(radius, CORNER_RADIUS_MIN_PX, CORNER_RADIUS_MAX_PX);
    if (radius == corner_gesture_radius(corner)) return;
    profile.radius_px[corner - CORNER_TOP_LEFT] = radius;
    local_corner_profile_save(&profile);
    ++revision;
}

void corner_gesture_toggle(void)
{
    if (!available || !profile.trained) return;
    profile.enabled = !profile.enabled;
    local_corner_profile_save(&profile);
    ++revision;
}

void corner_gesture_start_learning(void)
{
    memset(sample_counts, 0, sizeof(sample_counts));
    learning_done = false;
    ++revision;
}

unsigned corner_gesture_samples(corner_id_t corner)
{
    return corner >= CORNER_TOP_LEFT && corner <= CORNER_BOTTOM_LEFT ?
        sample_counts[corner - CORNER_TOP_LEFT] : 0;
}

static void learn(corner_id_t corner, const tap_pair_t *sample)
{
    const unsigned index = corner - CORNER_TOP_LEFT;
    if (sample_counts[index] == CORNER_SAMPLE_COUNT) return;
    samples[index][sample_counts[index]++] = *sample;
    ++revision;
    for (unsigned i = 0; i < CORNER_ACTIVE_COUNT; ++i) {
        if (sample_counts[i] < CORNER_SAMPLE_COUNT) return;
    }

    unsigned weakest = UINT16_MAX;
    for (unsigned i = 0; i < CORNER_ACTIVE_COUNT; ++i) {
        unsigned slowest = 0;
        for (unsigned j = 0; j < CORNER_SAMPLE_COUNT; ++j) {
            const tap_pair_t *p = &samples[i][j];
            slowest = maximum(slowest, p->gap_ms);
            if (p->peak_mg < weakest) weakest = p->peak_mg;
        }
        profile.max_gap_ms[i] = clamp(slowest + 100, 230, MAX_GAP_MS);
    }
    profile.threshold_mg = clamp(weakest * 3 / 5, 45, 1500);
    profile.trained = profile.enabled = 1;
    local_corner_profile_save(&profile);
    learning_done = true;
    ESP_LOGI(TAG, "Corner learning complete, impact threshold %u mg", (unsigned)profile.threshold_mg);
}

void corner_gesture_tick(uint32_t now, bool screen_off, bool learning)
{
    const gesture_mode_t next = !available ? IDLE :
        learning && !learning_done ? LEARNING :
        screen_off && profile.enabled && profile.trained ? SCREEN_OFF : IDLE;
    if (next != mode) {
        if ((mode == IDLE || next == IDLE) && !local_corner_imu_enable(next != IDLE)) {
            if (next != IDLE) {
                available = false;
                ++revision;
            }
        }
        mode = available ? next : IDLE;
        mode_started = now;
        armed = have_previous = have_pair = false;
    }
    if (mode == IDLE) return;
    if (armed && (second_down ? now - second_at > MAX_TOUCH_MS : now - first_at > MAX_GAP_MS)) {
        armed = false;
        have_previous = false;
    }
    if (now - last_poll < ACCEL_POLL_MS || now - mode_started < ACCEL_SETTLE_MS) return;
    if (armed && now - first_at > FIRST_PEAK_MS) return;

    last_poll = now;
    int16_t accel[3];
    if (!local_corner_imu_read(accel)) {
        have_previous = false;
        return;
    }
    int delta = 0;
    if (have_previous) {
        for (unsigned i = 0; i < 3; ++i) delta = maximum(delta, abs(accel[i] - previous_accel[i]));
    }
    memcpy(previous_accel, accel, sizeof(accel));
    have_previous = true;
    // The QMI8658 reports 8192 counts per g in its +/-4g range.
    const int peak = delta * 1000 / 8192;
    if (armed) {
        pair.peak_mg = maximum(pair.peak_mg, peak);
    } else if ((!have_pair || now - last_pair >= 220) &&
               peak >= (mode == LEARNING ? TRAINING_THRESHOLD_MG : profile.threshold_mg)) {
        pair = (tap_pair_t){ .peak_mg = peak };
        first_at = now;
        armed = true;
        released = second_down = false;
    }
}

bool corner_gesture_waiting_for_touch(void) { return armed; }

corner_id_t corner_gesture_touch(uint32_t now, const touch_sample_t *sample)
{
    if (!armed) return CORNER_NONE;
    if (second_down) {
        if (sample->down) {
            if (abs(sample->x - second_x) > TOUCH_SLOP || abs(sample->y - second_y) > TOUCH_SLOP) armed = false;
            return CORNER_NONE;
        }
        armed = false;
        have_pair = true;
        last_pair = now;
        if (second_corner < CORNER_TOP_LEFT || second_corner > CORNER_BOTTOM_LEFT) return CORNER_NONE;
        if (mode == LEARNING) {
            learn(second_corner, &pair);
            return CORNER_NONE;
        }
        if (pair.gap_ms <= profile.max_gap_ms[second_corner - CORNER_TOP_LEFT]) return second_corner;
        return CORNER_NONE;
    }
    if (!sample->down) {
        released = true;
    } else if (now - first_at < MIN_GAP_MS) {
        released = false;
    } else if (released) {
        second_down = true;
        second_at = now;
        second_corner = locate(sample->x, sample->y);
        second_x = sample->x;
        second_y = sample->y;
        pair.gap_ms = now - first_at;
    }
    return CORNER_NONE;
}

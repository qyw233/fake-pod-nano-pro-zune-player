#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SGL_PB_SETTINGS_DEFINED
#define SGL_PB_SETTINGS_DEFINED
enum {
    PB_GAIN_0V5 = 0,     /* 0.5 Vrms, HV_EN=0, OUT_FS=00 (low power default) */
    PB_GAIN_1V0 = 1,     /* 1.0 Vrms, HV_EN=0, OUT_FS=01 (32 ohm standard)   */
    PB_GAIN_1V4 = 2,     /* 1.41 Vrms, HV_EN=0, OUT_FS=10 (full load range)  */
    PB_GAIN_1V7 = 3,     /* 1.73 Vrms, HV_EN=1, OUT_FS=11 (>=600 ohm / Lite) */
    PB_GAIN_2V0 = 4,     /* 2.0 Vrms, HV_EN=1, OUT_FS=11, +1dB_EN=1          */
    PB_GAIN_COUNT = 5,

    PB_AMP_CLASS_H = 0,  /* ADPT_PWR=111 (adaptive rail, lower power)        */
    PB_AMP_CLASS_AB = 1, /* ADPT_PWR=001 (fixed +/-VP_LDO rail)              */
    PB_AMP_COUNT = 2,

    PB_FILTER_FAST_LL = 0, /* Fast roll-off, low-latency (0x00)              */
    PB_FILTER_FAST_PC = 1, /* Fast roll-off, phase-compensated (0x40)        */
    PB_FILTER_SLOW_LL = 2, /* Slow roll-off, low-latency (0x80)              */
    PB_FILTER_SLOW_PC = 3, /* Slow roll-off, phase-compensated (0xC0)        */
    PB_FILTER_NOS = 4,     /* Non-oversampling emulation (0x20, Sec 5.9)     */
    PB_FILTER_COUNT = 5,

    PB_CURVE_STANDARD = 0, /* SGL piecewise curve: 50% = -18 dB              */
    PB_CURVE_SOFT = 1,     /* Fine low-end curve: 50% = -32 dB               */
    PB_CURVE_COUNT = 2,

    PB_RAMP_INSTANT = 0,   /* PCM_SZC=00 immediate                           */
    PB_RAMP_SOFT = 1,      /* PCM_SZC=10 soft ramp                           */
    PB_RAMP_ZERO_CROSS = 2,/* PCM_SZC=11 soft ramp + zero cross              */
    PB_RAMP_COUNT = 3,

    PB_BALANCE_MAX_HALF_DB = 12, /* +/-6.0 dB in 0.5 dB steps                */
    PB_VOL_MIN_MAX_PCT = 40,
    PB_VOL_MAX_MIN_PCT = 20,
    PB_VOL_SPAN_MIN_PCT = 10,
};

typedef struct {
    uint8_t output_level;   /* PB_GAIN_* (0..4)                              */
    uint8_t amp_class;      /* PB_AMP_* (0=Class H, 1=Class AB)              */
    uint8_t dac_filter;     /* PB_FILTER_* (0..4)                            */
    uint8_t high_pass;      /* 0=off, 1=on (0x090000 HIGH_PASS)              */
    int8_t  balance_half_db;/* -12..+12 (-=left louder, +=right louder)      */
    uint8_t volume_curve;   /* PB_CURVE_* (0=standard, 1=soft)               */
    uint8_t volume_ramp;    /* PB_RAMP_* (0=instant, 1=soft, 2=soft+zc)      */
    uint8_t min_volume;     /* 0..40 (%) step 5                              */
    uint8_t max_volume;     /* 20..100 (%) step 5                            */
    uint8_t auto_mute;      /* 0=off, 1=on (0x090003 PCM_AMUTE+AMUTEBEQA)    */
} cs43131_playback_settings_t;
typedef cs43131_playback_settings_t playback_settings_t;
#endif

cs43131_playback_settings_t cs43131_playback_defaults(void);
void cs43131_playback_sanitize(cs43131_playback_settings_t *settings);
cs43131_playback_settings_t cs43131_playback_get_active(void);
void cs43131_playback_set_active(const cs43131_playback_settings_t *settings);

/* Register value helpers computed from the active settings. */
void cs43131_playback_output_regs(uint8_t *class_h, uint8_t *hp_output);
uint8_t cs43131_playback_filter_reg(void);
uint8_t cs43131_playback_path_control_1(bool muted);
uint8_t cs43131_playback_path_control_1_soft_muted(void);

/* Volume curve, min/max range mapping, and L/R balance helpers. */
uint8_t cs43131_playback_map_percent(const cs43131_playback_settings_t *s, uint8_t raw_percent);
uint8_t cs43131_playback_effective_percent(uint8_t raw_percent);
uint8_t cs43131_playback_volume_to_half_db(uint8_t raw_percent);
void cs43131_playback_channel_attenuation(uint8_t base_half_db, uint8_t *left_a, uint8_t *right_b);

/* Thread-safe submission into AudioTask (implemented via audio_service overlay). */
bool audio_service_apply_playback_settings(const cs43131_playback_settings_t *settings, bool wait);

#ifdef __cplusplus
}
#endif

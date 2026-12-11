#include "cs43131_playback_settings.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

namespace {
portMUX_TYPE g_playback_lock = portMUX_INITIALIZER_UNLOCKED;

constexpr uint8_t default_output_level()
{
#if defined(SGL_PLAYER_DEFAULT_HIGH_VOLTAGE) && SGL_PLAYER_DEFAULT_HIGH_VOLTAGE
    return PB_GAIN_1V7;
#else
    return PB_GAIN_0V5;
#endif
}

constexpr uint8_t default_auto_mute()
{
#if defined(SGL_PLAYER_CS43131_LITE_DEFAULTS) && SGL_PLAYER_CS43131_LITE_DEFAULTS
    return 0U;
#else
    return 1U;
#endif
}

cs43131_playback_settings_t make_defaults()
{
    cs43131_playback_settings_t s = {};
    s.output_level = default_output_level();
    s.amp_class = PB_AMP_CLASS_H;
    s.dac_filter = PB_FILTER_FAST_LL;
    s.high_pass = 1U;
    s.balance_half_db = 0;
    s.volume_curve = PB_CURVE_STANDARD;
    s.volume_ramp = PB_RAMP_SOFT;
    s.min_volume = 0U;
    s.max_volume = 100U;
    s.auto_mute = default_auto_mute();
    return s;
}

cs43131_playback_settings_t g_active = make_defaults();

uint8_t interp_half_db(uint8_t percent, uint8_t p0, uint8_t s0, uint8_t p1, uint8_t s1)
{
    const uint16_t span = static_cast<uint16_t>(p1 - p0);
    const uint16_t offset = static_cast<uint16_t>(percent - p0);
    const uint16_t delta = static_cast<uint16_t>(s0 - s1);
    return static_cast<uint8_t>(s0 - ((offset * delta + span / 2U) / span));
}

/* Standard SGL piecewise curve: 50% = -18 dB, 30% = -26 dB, 100% = 0 dB. */
uint8_t standard_curve_half_db(uint8_t percent)
{
    if (percent == 0U) return 200U;
    if (percent <= 1U) return 108U;
    if (percent <= 5U) return interp_half_db(percent, 1U, 108U, 5U, 96U);
    if (percent <= 10U) return interp_half_db(percent, 5U, 96U, 10U, 84U);
    if (percent <= 20U) return interp_half_db(percent, 10U, 84U, 20U, 66U);
    if (percent <= 30U) return interp_half_db(percent, 20U, 66U, 30U, 52U);
    if (percent <= 40U) return interp_half_db(percent, 30U, 52U, 40U, 44U);
    if (percent <= 50U) return interp_half_db(percent, 40U, 44U, 50U, 36U);
    if (percent <= 60U) return interp_half_db(percent, 50U, 36U, 60U, 28U);
    if (percent <= 70U) return interp_half_db(percent, 60U, 28U, 70U, 20U);
    if (percent <= 80U) return interp_half_db(percent, 70U, 20U, 80U, 14U);
    if (percent <= 90U) return interp_half_db(percent, 80U, 14U, 90U, 8U);
    return interp_half_db(percent, 90U, 8U, 100U, 0U);
}

/* Soft / fine low-end curve (close to Nano Lite contour): 50% = -32 dB, 30% = -44 dB. */
uint8_t soft_curve_half_db(uint8_t percent)
{
    if (percent == 0U) return 200U;
    if (percent <= 1U) return 148U;
    if (percent <= 5U) return interp_half_db(percent, 1U, 148U, 5U, 134U);
    if (percent <= 10U) return interp_half_db(percent, 5U, 134U, 10U, 120U);
    if (percent <= 20U) return interp_half_db(percent, 10U, 120U, 20U, 102U);
    if (percent <= 30U) return interp_half_db(percent, 20U, 102U, 30U, 88U);
    if (percent <= 40U) return interp_half_db(percent, 30U, 88U, 40U, 76U);
    if (percent <= 50U) return interp_half_db(percent, 40U, 76U, 50U, 64U);
    if (percent <= 60U) return interp_half_db(percent, 50U, 64U, 60U, 52U);
    if (percent <= 70U) return interp_half_db(percent, 60U, 52U, 70U, 38U);
    if (percent <= 80U) return interp_half_db(percent, 70U, 38U, 80U, 24U);
    if (percent <= 90U) return interp_half_db(percent, 80U, 24U, 90U, 12U);
    return interp_half_db(percent, 90U, 12U, 100U, 0U);
}

uint8_t round_step5(uint8_t v)
{
    return static_cast<uint8_t>(((v + 2U) / 5U) * 5U);
}
} // namespace

extern "C" {

cs43131_playback_settings_t cs43131_playback_defaults(void)
{
    return make_defaults();
}

void cs43131_playback_sanitize(cs43131_playback_settings_t *s)
{
    if (!s) return;
    if (s->output_level >= PB_GAIN_COUNT) s->output_level = default_output_level();
    if (s->amp_class >= PB_AMP_COUNT) s->amp_class = PB_AMP_CLASS_H;
    if (s->dac_filter >= PB_FILTER_COUNT) s->dac_filter = PB_FILTER_FAST_LL;
    s->high_pass = s->high_pass ? 1U : 0U;
    if (s->balance_half_db < -PB_BALANCE_MAX_HALF_DB) s->balance_half_db = -PB_BALANCE_MAX_HALF_DB;
    if (s->balance_half_db > PB_BALANCE_MAX_HALF_DB) s->balance_half_db = PB_BALANCE_MAX_HALF_DB;
    if (s->volume_curve >= PB_CURVE_COUNT) s->volume_curve = PB_CURVE_STANDARD;
    if (s->volume_ramp >= PB_RAMP_COUNT) s->volume_ramp = PB_RAMP_SOFT;
    s->max_volume = round_step5(s->max_volume > 100U ? 100U : s->max_volume);
    if (s->max_volume < PB_VOL_MAX_MIN_PCT) s->max_volume = PB_VOL_MAX_MIN_PCT;
    s->min_volume = round_step5(s->min_volume > static_cast<uint8_t>(PB_VOL_MIN_MAX_PCT)
        ? static_cast<uint8_t>(PB_VOL_MIN_MAX_PCT) : s->min_volume);
    if (s->min_volume + PB_VOL_SPAN_MIN_PCT > s->max_volume) {
        s->min_volume = s->max_volume >= PB_VOL_SPAN_MIN_PCT
            ? static_cast<uint8_t>(s->max_volume - PB_VOL_SPAN_MIN_PCT)
            : 0U;
    }
    s->auto_mute = s->auto_mute ? 1U : 0U;
}

cs43131_playback_settings_t cs43131_playback_get_active(void)
{
    portENTER_CRITICAL(&g_playback_lock);
    const cs43131_playback_settings_t copy = g_active;
    portEXIT_CRITICAL(&g_playback_lock);
    return copy;
}

void cs43131_playback_set_active(const cs43131_playback_settings_t *settings)
{
    if (!settings) return;
    cs43131_playback_settings_t clean = *settings;
    cs43131_playback_sanitize(&clean);
    portENTER_CRITICAL(&g_playback_lock);
    g_active = clean;
    portEXIT_CRITICAL(&g_playback_lock);
}

void cs43131_playback_output_regs(uint8_t *class_h, uint8_t *hp_output)
{
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    /* ADPT_PWR[4:2]: 111=Class H adaptive (0x1C), 001=Class AB fixed +/-VP_LDO (0x04). */
    const uint8_t adpt = (s.amp_class == PB_AMP_CLASS_AB) ? 0x04U : 0x1CU;
    uint8_t hv_en = 0x00U;
    uint8_t hp = 0x00U;
    switch (s.output_level) {
    case PB_GAIN_0V5:
        hv_en = 0x00U; hp = 0x00U; /* 0.5 Vrms */
        break;
    case PB_GAIN_1V0:
        hv_en = 0x00U; hp = 0x10U; /* 1.0 Vrms */
        break;
    case PB_GAIN_1V4:
        hv_en = 0x00U; hp = 0x20U; /* 1.41 Vrms */
        break;
    case PB_GAIN_1V7:
        hv_en = 0x02U; hp = 0x30U; /* 1.732 Vrms, HV_EN=1 */
        break;
    case PB_GAIN_2V0:
        hv_en = 0x02U; hp = 0x31U; /* 2.0 Vrms, HV_EN=1, +1dB_EN=1 */
        break;
    default:
        hv_en = 0x00U; hp = 0x00U;
        break;
    }
    if (class_h) *class_h = static_cast<uint8_t>(adpt | hv_en);
    if (hp_output) *hp_output = hp;
}

uint8_t cs43131_playback_filter_reg(void)
{
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    uint8_t reg = s.high_pass ? 0x02U : 0x00U;
    switch (s.dac_filter) {
    case PB_FILTER_FAST_LL: reg |= 0x00U; break;
    case PB_FILTER_FAST_PC: reg |= 0x40U; break;
    case PB_FILTER_SLOW_LL: reg |= 0x80U; break;
    case PB_FILTER_SLOW_PC: reg |= 0xC0U; break;
    case PB_FILTER_NOS:     reg |= 0x20U; break;
    default:                reg |= 0x00U; break;
    }
    return reg;
}

uint8_t cs43131_playback_path_control_1(bool muted)
{
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    /* bit 7: PCM_RAMP_DOWN=1 (soft ramp around filter changes)
     * bit 6: PCM_VOL_BEQA=0 (independent A/B volume for channel balance!)
     * bits 5:4: PCM_SZC (00=instant, 10=soft ramp, 11=soft ramp + zero-cross)
     * bits 3:2: PCM_AMUTE + PCM_AMUTEBEQA
     * bits 1:0: PCM_MUTE_A + PCM_MUTE_B */
    uint8_t szc = 0x20U;
    if (s.volume_ramp == PB_RAMP_INSTANT) szc = 0x00U;
    else if (s.volume_ramp == PB_RAMP_ZERO_CROSS) szc = 0x30U;
    const uint8_t amute = s.auto_mute ? 0x0CU : 0x00U;
    const uint8_t mute_bits = muted ? 0x03U : 0x00U;
    return static_cast<uint8_t>(0x80U | szc | amute | mute_bits);
}

uint8_t cs43131_playback_path_control_1_soft_muted(void)
{
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    const uint8_t amute = s.auto_mute ? 0x0CU : 0x00U;
    /* DS1155F2 Sec 5.9 requires PCM_SZC=10 (soft ramp) + both channels muted. */
    return static_cast<uint8_t>(0x80U | 0x20U | amute | 0x03U);
}

uint8_t cs43131_playback_map_percent(const cs43131_playback_settings_t *s, uint8_t raw_percent)
{
    if (raw_percent == 0U) return 0U;
    if (raw_percent > 100U) raw_percent = 100U;
    if (!s || (s->min_volume == 0U && s->max_volume >= 100U)) return raw_percent;
    /* Map raw_percent in [1..100] smoothly across [min_volume..max_volume].
     * Keep raw=0 as true mute; when min_volume=0, scale proportionally to max_volume. */
    if (s->min_volume == 0U) {
        const uint16_t scaled = (static_cast<uint16_t>(raw_percent) * s->max_volume + 50U) / 100U;
        return static_cast<uint8_t>(scaled == 0U ? 1U : scaled);
    }
    const uint16_t span = static_cast<uint16_t>(s->max_volume - s->min_volume);
    const uint16_t pos = raw_percent <= 5U ? 0U : static_cast<uint16_t>(raw_percent - 5U);
    const uint16_t mapped = s->min_volume + ((pos * span + 47U) / 95U);
    return static_cast<uint8_t>(mapped > s->max_volume ? s->max_volume : mapped);
}

uint8_t cs43131_playback_effective_percent(uint8_t raw_percent)
{
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    return cs43131_playback_map_percent(&s, raw_percent);
}

uint8_t cs43131_playback_volume_to_half_db(uint8_t raw_percent)
{
    const uint8_t eff = cs43131_playback_effective_percent(raw_percent);
    const cs43131_playback_settings_t s = cs43131_playback_get_active();
    return (s.volume_curve == PB_CURVE_SOFT) ? soft_curve_half_db(eff) : standard_curve_half_db(eff);
}

void cs43131_playback_channel_attenuation(uint8_t base_half_db, uint8_t *left_a, uint8_t *right_b)
{
    uint8_t a = base_half_db;
    uint8_t b = base_half_db;
    if (base_half_db < 200U) {
        const cs43131_playback_settings_t s = cs43131_playback_get_active();
        if (s.balance_half_db < 0) {
            /* Negative = shift toward Left (attenuate Right / channel B). */
            const uint16_t att = static_cast<uint16_t>(b) + static_cast<uint16_t>(-s.balance_half_db);
            b = static_cast<uint8_t>(att > 254U ? 254U : att);
        } else if (s.balance_half_db > 0) {
            /* Positive = shift toward Right (attenuate Left / channel A). */
            const uint16_t att = static_cast<uint16_t>(a) + static_cast<uint16_t>(s.balance_half_db);
            a = static_cast<uint8_t>(att > 254U ? 254U : att);
        }
    }
    if (left_a) *left_a = a;
    if (right_b) *right_b = b;
}

} // extern "C"

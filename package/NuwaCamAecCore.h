/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11 auto-exposure / analog-gain step controller for nuwa SM8550 camera sensors (#16).
 */
#ifndef NUWA_CAM_AEC_CORE_H
#define NUWA_CAM_AEC_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t exposure_lines;
    uint32_t gain_reg;
    uint32_t min_exp;
    uint32_t max_exp;
    uint32_t min_gain;
    uint32_t max_gain;
} NuwaCamAecState;

static inline uint32_t nuwa_cam_aec_clamp(uint32_t v, uint32_t lo, uint32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline void nuwa_cam_aec_init_ov32c(NuwaCamAecState *s) {
    if (!s) return;
    s->min_exp = 4u;
    s->max_exp = 1960u;
    s->min_gain = 256u;   /* 1x (Q8) */
    s->max_gain = 4096u;  /* 16x */
    s->exposure_lines = 400u;
    s->gain_reg = 512u;
}

static inline void nuwa_cam_aec_init_s5kjn1(NuwaCamAecState *s) {
    if (!s) return;
    s->min_exp = 4u;
    s->max_exp = 2350u;
    s->min_gain = 32u;    /* 1x (S5KJN1 0x0204: 32 == 1x) */
    s->max_gain = 512u;   /* 16x */
    s->exposure_lines = 480u;
    s->gain_reg = 64u;
}

/* Adjusts exposure first, then analog gain, using integer math only.
 * mean_luma / target_luma are in 0..255 domain. Returns 1 when changed. */
static inline int nuwa_cam_aec_step(NuwaCamAecState *s, uint32_t mean_luma, uint32_t target_luma) {
    if (!s || target_luma == 0u || s->max_exp < s->min_exp || s->max_gain < s->min_gain) return 0;
    const uint32_t tol = 10u;
    if (mean_luma + tol >= target_luma && mean_luma <= target_luma + tol) return 0;

    const uint32_t prev_exp = s->exposure_lines;
    const uint32_t prev_gain = s->gain_reg;
    const uint32_t safe_luma = (mean_luma < 8u) ? 8u : mean_luma;

    /* Mildly damped proportional step (50% toward target) to prevent oscillation. */
    uint64_t next_exp = ((uint64_t)s->exposure_lines * (uint64_t)(target_luma + safe_luma)) / (2ULL * (uint64_t)safe_luma);
    if (next_exp > (uint64_t)s->max_exp) {
        const uint64_t leftover = (next_exp * (uint64_t)s->gain_reg) / (uint64_t)s->max_exp;
        s->exposure_lines = s->max_exp;
        s->gain_reg = nuwa_cam_aec_clamp((uint32_t)(leftover > UINT32_MAX ? UINT32_MAX : leftover),
                                         s->min_gain, s->max_gain);
    } else if (next_exp < (uint64_t)s->min_exp) {
        s->exposure_lines = s->min_exp;
        s->gain_reg = s->min_gain;
    } else {
        s->exposure_lines = nuwa_cam_aec_clamp((uint32_t)next_exp, s->min_exp, s->max_exp);
        if (mean_luma > target_luma + tol && s->gain_reg > s->min_gain) {
            uint64_t ng = ((uint64_t)s->gain_reg * (uint64_t)(target_luma + safe_luma)) / (2ULL * (uint64_t)safe_luma);
            s->gain_reg = nuwa_cam_aec_clamp((uint32_t)(ng > UINT32_MAX ? UINT32_MAX : ng),
                                             s->min_gain, s->max_gain);
        }
    }
    return (s->exposure_lines != prev_exp || s->gain_reg != prev_gain) ? 1 : 0;
}

static inline uint8_t nuwa_cam_csiphy_settle_cnt(uint64_t link_freq_hz, uint64_t timer_clk_hz) {
    if (link_freq_hz == 0ULL || timer_clk_hz == 0ULL) return 0u;
    const uint64_t ui_ps = (1000000000000ULL / link_freq_hz) / 2ULL;
    const uint64_t t_hs_settle_ps = 85000ULL + 6ULL * ui_ps;
    const uint64_t timer_period_ps = 1000000000000ULL / timer_clk_hz;
    if (timer_period_ps == 0ULL) return 0u;
    const uint64_t raw = t_hs_settle_ps / timer_period_ps;
    return (raw > 6ULL) ? (uint8_t)(raw - 6ULL) : 0u;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_CAM_AEC_CORE_H */

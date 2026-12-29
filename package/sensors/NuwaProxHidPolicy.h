/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Pure C11 state machine & HID contract for TCS3720 proximity sensor (#30).
 *
 * Reference alignment:
 * - pubglite55-UniXNU-nuwa/package/NuwaSensorHid.cpp (BSD-2-Clause-Patent):
 *   UsagePage 0xFF00 / Usage 0x0008, Placement 1, Transport "ADSP", IOHIDEvent type 14.
 * - Kerfand-UniXNU-fuxi/package/SensorsCore.c (BSD-2-Clause-Patent):
 *   on-demand SSC proximity enable/disable by DetectionMode.
 * - iola1999-hackios-redmi-k90-annibale/docs/progress/2026-12-21-sensors-proximity-mask.md:
 *   NEAR = 0x0440 (Receiver | ReceiverCrudeMonitoring), FAR = 0x0000.
 */
#ifndef NUWA_PROX_HID_POLICY_H
#define NUWA_PROX_HID_POLICY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_PROX_USAGE_PAGE 0xFF00u
#define NUWA_PROX_USAGE      0x0008u
#define NUWA_PROX_PLACEMENT  1u
#define NUWA_PROX_EVENT_TYPE 14u
#define NUWA_PROX_MASK_NEAR  0x0440u
#define NUWA_PROX_MASK_FAR   0x0000u

#define NUWA_PROX_SSC_FAR    0
#define NUWA_PROX_SSC_NEAR   1

enum NuwaProxMode {
    NUWA_PROX_MODE_UNKNOWN = 0,
    NUWA_PROX_MODE_OFF     = 1,
    NUWA_PROX_MODE_ACTIVE  = 2
};

typedef struct {
    enum NuwaProxMode mode;
    uint64_t mode_value;
    uint32_t mode_seq;
    int always_on;
    int ssc_wanted;
    int ssc_active;
    int has_sample;
    int last_near;
    uint32_t last_raw_adc;
} NuwaProxState;

typedef struct {
    int send_enable;
    int send_disable;
    int dispatch_now;
    uint16_t mask;
    uint32_t level;
} NuwaProxAction;

static inline uint16_t nuwa_prox_mask_for_near(int near) {
    return near ? (uint16_t)NUWA_PROX_MASK_NEAR : (uint16_t)NUWA_PROX_MASK_FAR;
}

static inline uint32_t nuwa_prox_clamp_adc(uint64_t raw_adc) {
    return (raw_adc > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)raw_adc;
}

static inline void nuwa_prox_init(NuwaProxState *s, int always_on) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->mode = NUWA_PROX_MODE_UNKNOWN;
    s->always_on = always_on ? 1 : 0;
    s->ssc_wanted = s->always_on ? 1 : 0;
}

static inline void nuwa_prox_set_detection_mode(NuwaProxState *s,
                                                uint64_t value,
                                                NuwaProxAction *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!s) return;

    const int was_wanted = s->ssc_wanted;
    const enum NuwaProxMode prev_mode = s->mode;

    if (value == 0u) {
        s->mode = NUWA_PROX_MODE_OFF;
        s->mode_value = 0u;
        s->mode_seq++;
        s->ssc_wanted = s->always_on ? 1 : 0;
        if (!s->ssc_wanted && (was_wanted || s->ssc_active)) {
            if (out) out->send_disable = 1;
        }
        return;
    }

    s->mode = NUWA_PROX_MODE_ACTIVE;
    s->mode_value = value;
    s->mode_seq++;
    s->ssc_wanted = 1;

    if (out) {
        if (!was_wanted && !s->ssc_active) {
            out->send_enable = 1;
        } else if (prev_mode != NUWA_PROX_MODE_ACTIVE && !s->ssc_active) {
            out->send_enable = 1;
        }
        /* Replay cached state on OFF/UNKNOWN->ACTIVE or ACTIVE(m1)->ACTIVE(m2). */
        if (s->has_sample) {
            out->dispatch_now = 1;
            out->mask = nuwa_prox_mask_for_near(s->last_near);
            out->level = s->last_raw_adc;
        }
    }
}

static inline void nuwa_prox_on_ssc_sample(NuwaProxState *s,
                                           int64_t ssc_type,
                                           uint64_t raw_adc,
                                           NuwaProxAction *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!s) return;

    const int near = (ssc_type == (int64_t)NUWA_PROX_SSC_NEAR) ? 1 : 0;
    const uint32_t level = nuwa_prox_clamp_adc(raw_adc);

    s->has_sample = 1;
    s->last_near = near;
    s->last_raw_adc = level;

    if (out && (s->mode == NUWA_PROX_MODE_ACTIVE || s->always_on)) {
        out->dispatch_now = 1;
        out->mask = nuwa_prox_mask_for_near(near);
        out->level = level;
    }
}

static inline void nuwa_prox_on_display_power(NuwaProxState *s,
                                              int display_on,
                                              NuwaProxAction *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!s) return;
    (void)display_on;
    /* Proximity stays enabled during screen-off only when DetectionMode != 0 (or always_on). */
    const int wanted = (s->mode == NUWA_PROX_MODE_ACTIVE || s->always_on) ? 1 : 0;
    if (wanted && !s->ssc_active) {
        s->ssc_wanted = 1;
        if (out) out->send_enable = 1;
    } else if (!wanted && s->ssc_active) {
        s->ssc_wanted = 0;
        if (out) out->send_disable = 1;
    } else {
        s->ssc_wanted = wanted;
    }
}

static inline int nuwa_prox_copy_event(const NuwaProxState *s,
                                       uint32_t event_type,
                                       uint16_t *mask_out,
                                       uint32_t *level_out) {
    if (!s || event_type != NUWA_PROX_EVENT_TYPE) return 0;
    if (s->mode != NUWA_PROX_MODE_ACTIVE && !s->always_on) return 0;
    if (!s->has_sample) return 0;
    if (mask_out) *mask_out = nuwa_prox_mask_for_near(s->last_near);
    if (level_out) *level_out = s->last_raw_adc;
    return 1;
}

static inline int nuwa_prox_should_route_769(int is_prox_port,
                                             uint64_t ev_suid_lo,
                                             uint64_t ev_suid_hi,
                                             uint64_t prox_suid_lo,
                                             uint64_t prox_suid_hi) {
    if (!is_prox_port) return 0;
    if (prox_suid_lo == 0u && prox_suid_hi == 0u) return 0;
    return (ev_suid_lo == prox_suid_lo && ev_suid_hi == prox_suid_hi) ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PROX_HID_POLICY_H */

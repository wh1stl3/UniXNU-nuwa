/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaPrimeParkPolicy.h — Pure C11 dynamic Prime (CPU7 / Cortex-X3) parking policy
 * for SM8550 (nuwa / iOS 18.6.2 22G100).
 *
 * Adapted from iola1999 K90 sched_perfcontrol_update_recommended_cores() Prime parking
 * findings (docs/freq-policy-comparison.md: -0.40 W during 120 Hz light scrolling).
 *
 * Zero XNU/IOKit/register dependencies; host-tested under ASan+UBSan.
 */
#ifndef NUWA_PRIME_PARK_POLICY_H
#define NUWA_PRIME_PARK_POLICY_H

#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_CPU_MASK_PARK_PRIME        0x7Fu      /* Clears bit 7 (CPU7 / X3 Prime) */
#define NUWA_PRIME_PARK_IDLE_HOLD_NS    150000000ULL /* 150 ms static idle -> park Prime */
#define NUWA_PRIME_PARK_SCROLL_HOLD_NS  250000000ULL /* 250 ms light scroll -> park Prime */
#define NUWA_PRIME_PARK_SELF_BUSY_PM    350u       /* >= 35% Prime busy -> unpark immediately (HyperOS up_migrate_prime=35) */
#define NUWA_PRIME_PARK_SCROLL_SELF_PM  250u       /* < 25% Prime busy required for scroll-park */
#define NUWA_PRIME_PARK_GOLD_MAX_PM     650u       /* >= 65% single Gold busy -> unpark immediately */
#define NUWA_PRIME_PARK_SCROLL_GOLD_PM  450u       /* < 45% max Gold busy required for scroll-park */
#define NUWA_PRIME_PARK_GOLD_SUM_PM     1600u      /* >= 160% total Gold busy -> unpark immediately */
#define NUWA_PRIME_PARK_GPU_BUSY_PCT    35u        /* >= 35% GPU busy -> unpark for feed headroom */

struct nuwa_prime_park_state {
    uint64_t calm_ns;
    bool     parked;
};

static inline void nuwa_prime_park_reset(struct nuwa_prime_park_state *st)
{
    if (!st) return;
    st->calm_ns = 0ULL;
    st->parked = false;
}

/*
 * Update dynamic Prime parking state.
 * Returns true when CPU7 (Prime) should be parked (bit 7 cleared in recommended_cores).
 * Unparks with zero latency on any burst, cold-launch, WI overrun, high Gold/Prime load,
 * or heavy GPU rendering.
 */
static inline bool nuwa_prime_park_update(struct nuwa_prime_park_state *st,
                                          bool enabled,
                                          bool sched_ready,
                                          bool display_on,
                                          bool cold_launch_active,
                                          bool compute_burst_active,
                                          bool wi_overrun_active,
                                          bool touch_active,
                                          bool heavy_framing,
                                          uint32_t prime_busy_pm,
                                          uint32_t gold_max_busy_pm,
                                          uint32_t gold_sum_busy_pm,
                                          uint32_t gpu_busy_pct,
                                          uint64_t dt_ns)
{
    if (!st) return false;
    if (!enabled || !sched_ready || !display_on) {
        st->calm_ns = 0ULL;
        st->parked = false;
        return false;
    }

    /* Immediate zero-latency unpark conditions (incl. HyperOS CORE_CTL_PRIME=1 on heavy scroll). */
    if (cold_launch_active ||
        compute_burst_active ||
        wi_overrun_active ||
        prime_busy_pm >= NUWA_PRIME_PARK_SELF_BUSY_PM ||
        gold_max_busy_pm >= NUWA_PRIME_PARK_GOLD_MAX_PM ||
        gold_sum_busy_pm >= NUWA_PRIME_PARK_GOLD_SUM_PM ||
        gpu_busy_pct >= NUWA_PRIME_PARK_GPU_BUSY_PCT) {
        st->calm_ns = 0ULL;
        st->parked = false;
        return false;
    }

    const bool static_calm = !touch_active && !heavy_framing;
    const bool light_scroll_calm = heavy_framing &&
                                   gold_max_busy_pm < NUWA_PRIME_PARK_SCROLL_GOLD_PM &&
                                   prime_busy_pm < NUWA_PRIME_PARK_SCROLL_SELF_PM;
    if (!static_calm && !light_scroll_calm) {
        /* Touch without heavy framing or moderate Gold load: hold current state, reset timer. */
        st->calm_ns = 0ULL;
        return st->parked;
    }

    if (st->calm_ns < UINT64_MAX - dt_ns) {
        st->calm_ns += dt_ns;
    } else {
        st->calm_ns = UINT64_MAX;
    }

    const uint64_t need_ns = static_calm
        ? NUWA_PRIME_PARK_IDLE_HOLD_NS
        : NUWA_PRIME_PARK_SCROLL_HOLD_NS;
    if (!st->parked && st->calm_ns >= need_ns) {
        st->parked = true;
    }
    return st->parked;
}

/* Combine gold_shed recommended_cores mask with Prime parking bit (CPU7). */
static inline uint32_t nuwa_prime_park_combine_mask(uint32_t gold_shed_mask, bool park_prime)
{
    return park_prime ? (gold_shed_mask & NUWA_CPU_MASK_PARK_PRIME) : gold_shed_mask;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PRIME_PARK_POLICY_H */

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C SM8550 (nuwa) touch boost, heavy-framing relaxation, L3 tier, and active
 * quiet-idle policy helpers ported from iOS 16 milestone (77defc7:package/nuwa-gpu/NuwaCpuFreqPolicy.h).
 * Shared between CpuFreqProbe.cpp and host unit tests. Nothing here touches hardware registers. */
#ifndef NUWA_CPU_FREQ_POLICY_H
#define NUWA_CPU_FREQ_POLICY_H

#include <stdint.h>

/* Active touch/scroll floor & cooldown windows (eliminates 64 ms transient frequency dips). */
#define NUWA_CPUFREQ_TOUCH_FLOOR_PCT     75u
#define NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT  65u
#define NUWA_CPUFREQ_TOUCH_BOOST_MS      500u          /* 500 ms touch boost window (#43) */
#define NUWA_CPUFREQ_COOLDOWN_NS         600000000ULL  /* >= 600 ms post-touch cooldown for scroll inertia */
#define NUWA_CPUFREQ_FRAME_IDLE_NS       250000000ULL  /* >= 250 ms without display flips before quiet idle */
#define NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS 200000000ULL  /* hold OPP >= 200 ms while display is actively flipping */
#define NUWA_CPUFREQ_IDLE_DOWN_HOLD_NS   64000000ULL   /* fast step-down only once screen is genuinely static */

/* Distinguish genuine heavy rendering from light 10-60 Hz animations/spinners/cursors
 * so low-utilization static frames do not pin Gold/Prime/L3 clocks. */
static inline int nuwa_cpufreq_heavy_framing(
    int framing,
    int boost,
    uint32_t d1_busy_pm,
    uint32_t d2_busy_pm,
    uint32_t sum_busy_pm)
{
    if (!framing) return 0;
    if (d2_busy_pm >= 350u || d1_busy_pm >= 400u || sum_busy_pm >= 1800u) return 1;
    if (boost && (d2_busy_pm >= 150u || d1_busy_pm >= 200u)) return 1;
    return 0;
}

/* Enter quiet-idle lowest-OPP clamping only when the display is off or
 * the screen has been genuinely static (>= 250 ms without display flips) with
 * no touch boost, no heavy framing, and no active VPU video decode. */
static inline int nuwa_cpufreq_quiet_idle(
    int display_on,
    int touch_boost,
    int heavy_framing,
    int frame_idle_250ms,
    int video_active)
{
    if (!display_on) return 1;
    if (touch_boost || heavy_framing || video_active) return 0;
    return frame_idle_250ms ? 1 : 0;
}

/* Compute per-domain minimum frequency floor (% of domain non-turbo max):
 * - d0 (A510): 0% (purely utilization-driven, sheds power first under thermal pressure)
 * - d1/d2: >= 75% on touch boost, 50%/100% on heavy_framing (never cliff-cut at 75 C),
 *   >= 50% during >= 200 ms post-touch cooldown. */
static inline uint32_t nuwa_cpufreq_domain_floor_pct(
    unsigned domain,
    int heavy_framing,
    int boost,
    int display_on,
    uint64_t quiet_ns)
{
    if (domain == 0u) return 0u;
    uint32_t pct = 0u;
    if (heavy_framing) {
        pct = (domain == 2u) ? 100u : 50u;
    }
    if (boost) {
        if (pct < NUWA_CPUFREQ_TOUCH_FLOOR_PCT) pct = NUWA_CPUFREQ_TOUCH_FLOOR_PCT;
    } else if (display_on && quiet_ns < NUWA_CPUFREQ_COOLDOWN_NS) {
        if (pct < NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT) pct = NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT;
    }
    return pct;
}

/* Down-step hold window: hold OPPs >= 200 ms while display is actively flipping or boosted,
 * and drop back to 64 ms only when the display is off or static for >= 250 ms. */
static inline uint64_t nuwa_cpufreq_down_hold_ns(
    int display_on,
    int boost,
    int heavy_framing,
    int frame_idle_250ms)
{
    if (display_on && (boost || heavy_framing || !frame_idle_250ms)) {
        return NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS;
    }
    return NUWA_CPUFREQ_IDLE_DOWN_HOLD_NS;
}

/* Instant WI/overdue-frame boost gate: active only when screen is on. */
static inline int nuwa_cpufreq_wi_boost_active(
    int display_on,
    int wi_boost,
    int wi_overrun)
{
    if (!display_on) return 0;
    return (wi_boost || wi_overrun) ? 1 : 0;
}

#endif /* NUWA_CPU_FREQ_POLICY_H */

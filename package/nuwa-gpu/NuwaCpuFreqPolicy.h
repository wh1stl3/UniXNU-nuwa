/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C SM8550 (nuwa) touch boost, heavy-framing relaxation, L3 tier, and handheld
 * thermal policy helpers ported from pubglite55-UniXNU-nuwa (ThermalPolicy.h & CpuFreqProbe.cpp).
 * Shared between NuwaCpuFreq.cpp and host ASan/UBSan unit tests. */
#ifndef NUWA_CPU_FREQ_POLICY_H
#define NUWA_CPU_FREQ_POLICY_H

#include <stdint.h>

/* Distinguish genuine heavy rendering from light 10-60 Hz web animations/spinners/cursors
 * so low-utilization frames do not pin Gold/Prime/L3 clocks. */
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
 * the screen has been genuinely static (>=250 ms without display flips) with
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

/* Decide shared L3 tier (0=min, 1=mid 50%, 2=max 100%). */
static inline uint32_t nuwa_cpufreq_l3_tier(
    int display_on,
    int heavy_framing,
    int boost,
    uint32_t d0_busy_pm,
    uint32_t d1_busy_pm,
    uint32_t d2_busy_pm,
    uint32_t sum_busy_pm)
{
    if (!display_on) return 0u;
    if (heavy_framing || d2_busy_pm >= 550u || d1_busy_pm >= 550u || sum_busy_pm >= 3000u) return 2u;
    if (boost || d2_busy_pm >= 250u || d1_busy_pm >= 300u || d0_busy_pm >= 500u || sum_busy_pm >= 1500u) return 1u;
    return 0u;
}

/* Compute per-domain minimum frequency floor (% of domain non-turbo max):
 * - d0 (A510): 0% (purely utilization-driven)
 * - d1/d2: 75% on touch boost, 50%/100% on heavy_framing, 50% during 192ms post-touch cooldown. */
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
        if (pct < 75u) pct = 75u;
    } else if (display_on && quiet_ns < 192000000ULL) {
        if (pct < 50u) pct = 50u;
    }
    return pct;
}

/* Handheld chassis thermal cap (%): E-cluster (d0) sheds power FIRST (72/76/80 C domain or
 * 78/82/86 C p_hot) to keep skin/battery temperature down while leaving thermal headroom for Gold/Prime. */
static inline uint32_t nuwa_cpufreq_domain_thermal_cap_pct(
    unsigned domain,
    int32_t dom_deci_c,
    int32_t p_hot_deci_c,
    uint32_t global_cap_pct)
{
    uint32_t pct = global_cap_pct;
    if (domain == 0u) {
        uint32_t e_cap = 100u;
        if (dom_deci_c >= 800 || p_hot_deci_c >= 860) {
            e_cap = 0u;
        } else if (dom_deci_c >= 760 || p_hot_deci_c >= 820) {
            e_cap = 50u;
        } else if (dom_deci_c >= 720 || p_hot_deci_c >= 780) {
            e_cap = 75u;
        }
        if (e_cap < pct) pct = e_cap;
    }
    return pct;
}

#endif /* NUWA_CPU_FREQ_POLICY_H */

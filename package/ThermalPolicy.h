/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C ACK/SM8550-aligned thermal and DCVS policy helpers shared by CpuFreqProbe.cpp and GpuPowerProbe.cpp
 * and exercised directly by host ASan/UBSan tests. Nothing here touches hardware registers. */
#ifndef SHENG_THERMAL_POLICY_H
#define SHENG_THERMAL_POLICY_H
#include <stdint.h>
#include "ThermalProbe.h"

#ifndef SHENG_THERMAL_RO_CONST
#ifdef __APPLE__
#define SHENG_THERMAL_RO_CONST __attribute__((section("__DATA_CONST,__const")))
#else
#define SHENG_THERMAL_RO_CONST
#endif
#endif

/* Check thermal snapshot freshness, tolerating <= 100 ms forward clock skew if samplerThread published
 * concurrently after a reader sampled its own timestamp. */
static inline int sheng_thermal_snapshot_fresh(
    uint32_t sample_count,
    uint64_t sample_ns,
    uint64_t now_ns,
    uint64_t max_age_ns)
{
    if (!sample_count || !sample_ns) return 0;
    if (now_ns >= sample_ns) return (now_ns - sample_ns) <= max_age_ns;
    return (sample_ns - now_ns) <= 100000000ull;
}

/* Update DDR/mem-thermal hysteresis state (Xiaomi 13 Pro / SM8550 handheld envelope: trip 80 C, clear < 75 C). */
static inline void sheng_thermal_mem_update(int *active, int32_t mem_mc)
{
    if (!active) return;
    if (mem_mc == THERMAL_NONE) {
        *active = 0;
    } else if (mem_mc >= 80000) {
        *active = 1;
    } else if (mem_mc < 75000) {
        *active = 0;
    }
}

/* Distinguish genuine heavy rendering from light 60 Hz compositor/spinner/clock redraws so
 * idle 60 Hz GPU submits (e.g. d1=24%, d2=4%) do not pin Prime X3 at 2.96 GHz, L3 at 1.80 GHz,
 * and LPDDR5X at Tier 2 (68.8 GB/s + ACV perfmode). */
static inline int sheng_cpufreq_heavy_framing(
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

/* Decide shared L3 + LPDDR5X/ACV memory BCM tier (0=min, 1=mid, 2=max). */
static inline uint32_t sheng_cpufreq_mem_tier(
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

/* Domain-aware active thermal cap (% of non-turbo max), tuned for Xiaomi 13 Pro (nuwa) handheld chassis:
 * - Board safety overrides always win: SLEEPING (4) -> E floor / P 50%; TRAPPING (3) -> E floor / P 65%.
 * - E-cluster (d0, 3xA510) sheds power FIRST (72/76/80 C domain or 78/82/86 C p_hot), freeing SoC thermal
 *   budget for Gold (d1) and Prime X3 (d2) before chassis skin/battery temperatures climb past ~37 C.
 * - Gold (d1) stays 100% below 76 C and ramps smoothly 100% -> 45% across 76..86 C (HW LMh regulates sub-ms).
 * - Prime (d2) stays 100% below 78 C and ramps smoothly 100% -> 45% across 78..88 C.
 * - DDR mem-thermal active (>= 80 C, clears < 75 C) bounds d1/d2 to <= 80% and d0 to <= 66%. */
static inline uint32_t sheng_thermal_domain_cap_pct(
    unsigned domain,
    int32_t domain_mc,
    int32_t p_hot_mc,
    uint32_t pressure_level,
    int p_lmh_active,
    int e_shed_enabled,
    int mem_thermal_active)
{
    if (pressure_level >= 4u) return domain == 0u ? 0u : 50u;
    if (pressure_level == 3u) return domain == 0u ? 0u : 65u;

    uint32_t pct = 100u;
    if (domain == 0u) {
        if (e_shed_enabled) {
            /* A510 (d0) sheds first on handheld thermal soak (74/78/82 C domain or 78/82/86 C p_hot). */
            (void)p_lmh_active;
            if ((domain_mc != THERMAL_NONE && domain_mc >= 82000) ||
                (p_hot_mc != THERMAL_NONE && p_hot_mc >= 86000)) {
                pct = 50u;
            } else if ((domain_mc != THERMAL_NONE && domain_mc >= 78000) ||
                       (p_hot_mc != THERMAL_NONE && p_hot_mc >= 82000)) {
                pct = 65u;
            } else if ((domain_mc != THERMAL_NONE && domain_mc >= 74000) ||
                       (p_hot_mc != THERMAL_NONE && p_hot_mc >= 78000)) {
                pct = 80u;
            }
        } else if (domain_mc != THERMAL_NONE && domain_mc >= 78000) {
            if (domain_mc >= 88000) pct = 50u;
            else pct = 100u - (uint32_t)(((uint64_t)(domain_mc - 78000) * 50ull) / 10000ull);
        }
        if (mem_thermal_active && pct > 66u) pct = 66u;
        return pct;
    }

    if (domain == 1u) {
        if (domain_mc != THERMAL_NONE && domain_mc >= 76000) {
            if (domain_mc >= 86000) pct = 45u;
            else pct = 100u - (uint32_t)(((uint64_t)(domain_mc - 76000) * 55ull) / 10000ull);
        }
    } else {
        if (domain_mc != THERMAL_NONE && domain_mc >= 78000) {
            if (domain_mc >= 88000) pct = 45u;
            else pct = 100u - (uint32_t)(((uint64_t)(domain_mc - 78000) * 55ull) / 10000ull);
        }
    }

    if (mem_thermal_active && pct > 80u) pct = 80u;
    return pct;
}

/* Convert domain thermal cap percentage to kHz, always preserving the spinlock-safe E-cluster floor. */
static inline uint32_t sheng_thermal_domain_cap_khz(
    unsigned domain,
    uint32_t non_turbo_max_khz,
    uint32_t e_floor_khz,
    int32_t domain_mc,
    int32_t p_hot_mc,
    uint32_t pressure_level,
    int p_lmh_active,
    int e_shed_enabled,
    int mem_thermal_active)
{
    const uint32_t pct = sheng_thermal_domain_cap_pct(
        domain, domain_mc, p_hot_mc, pressure_level, p_lmh_active, e_shed_enabled, mem_thermal_active);
    uint64_t cap = ((uint64_t)non_turbo_max_khz * (uint64_t)pct) / 100ull;
    if (domain == 0u && e_floor_khz && non_turbo_max_khz >= 1500000u && cap < e_floor_khz) {
        cap = e_floor_khz;
    }
    if (cap > non_turbo_max_khz) cap = non_turbo_max_khz;
    return (uint32_t)cap;
}

/* R11: Efficiency-knee cap for A510 (d0) during active framing/gold_shed so 3xA510 never hits the
 * 1785-2016 MHz V^2*f cliff that steals 365-614 MHz from Prime X3 (d2) via SM8550 package power LMh. */
static inline uint32_t sheng_d0_framing_cap_khz(
    uint32_t non_turbo_max_khz,
    uint32_t e_floor_khz,
    int enabled,
    int framing,
    uint32_t d2_busy_pm,
    int d2_clipped,
    int d2_severe_clip,
    int p_lmh_active,
    unsigned gold_shed_level)
{
    if (!enabled || (!framing && !gold_shed_level) || d2_busy_pm < 500u || non_turbo_max_khz < 1500000u)
        return non_turbo_max_khz;
    if (!d2_clipped && !d2_severe_clip && !p_lmh_active && gold_shed_level == 0u)
        return non_turbo_max_khz;
    uint32_t cap = 1344000u;
    if (d2_severe_clip) cap = 902400u;
    else if (d2_clipped || p_lmh_active) cap = 1017600u;
    if (e_floor_khz && cap < e_floor_khz) cap = e_floor_khz;
    if (cap > non_turbo_max_khz) cap = non_turbo_max_khz;
    return cap;
}

/* R6/R11: LMh/load-reactive Gold (d1) anti-overvoltage cap protecting Prime X3 (d2) on shared VDD_APC1. */
static inline uint32_t sheng_d1_lmh_cap_khz(
    uint32_t non_turbo_max_khz,
    uint32_t cap_khz,
    int enabled,
    int framing,
    uint32_t d2_busy_pm,
    int d2_clipped,
    unsigned d1_hot_cores,
    int32_t p_hot_mc,
    unsigned gold_shed_level)
{
    if (!enabled || (!framing && !gold_shed_level) || d2_busy_pm < 500u || non_turbo_max_khz < 2000000u)
        return non_turbo_max_khz;
    if (!d2_clipped && gold_shed_level == 0u && (p_hot_mc == THERMAL_NONE || p_hot_mc < 76000))
        return non_turbo_max_khz;
    uint32_t base = cap_khz ? cap_khz : 2323200u;
    if (base < 2188800u) base = 2188800u;
    if (base > non_turbo_max_khz) base = non_turbo_max_khz;
    const uint32_t tighter = base > 2188800u ? 2188800u : base;

    if (gold_shed_level >= 1u && d2_clipped) {
        const uint32_t shed_clip_cap = 2054400u;
        return shed_clip_cap < non_turbo_max_khz ? shed_clip_cap : non_turbo_max_khz;
    }
    if (d2_clipped || d1_hot_cores >= 3u) {
        return tighter < non_turbo_max_khz ? tighter : non_turbo_max_khz;
    }
    if (d1_hot_cores >= 2u || gold_shed_level != 0u) {
        if (p_hot_mc != THERMAL_NONE && p_hot_mc >= 85000) {
            return tighter < non_turbo_max_khz ? tighter : non_turbo_max_khz;
        }
        return base;
    }
    if (p_hot_mc != THERMAL_NONE && p_hot_mc >= 90000) {
        const uint32_t warm_cap = 2457600u;
        return warm_cap < non_turbo_max_khz ? warm_cap : non_turbo_max_khz;
    }
    return non_turbo_max_khz;
}

/* R12: 0xBFu-fixed-default Gold WFI core-parking policy for SM8550 VDD_APC1. */
#define SHENG_CPU_MASK_ALL         0xFFu
#define SHENG_CPU_MASK_SHED_A710_1 0xBFu
#define SHENG_CPU_MASK_SHED_A710_2 0x9Fu

struct sheng_gold_shed_state {
    uint8_t active;
    uint8_t stage2_clip_armed;
    uint64_t hold_ns;
    uint64_t stage2_clip_ns;
    uint64_t stage2_hold_ns;
};

static inline uint32_t sheng_gold_shed_update(
    struct sheng_gold_shed_state *st,
    unsigned shed_mode,
    int ready,
    int framing,
    uint32_t d2_busy_pm,
    int d2_clipped,
    int d2_stage2_clip,
    unsigned d1_hot_cores,
    uint32_t pressure_level,
    uint64_t dt_ns)
{
    if (!st) return SHENG_CPU_MASK_ALL;
    if (shed_mode == 0u || !ready || pressure_level >= 3u) {
        st->active = 0u;
        st->stage2_clip_armed = 0u;
        st->hold_ns = 0ull;
        st->stage2_clip_ns = 0ull;
        st->stage2_hold_ns = 0ull;
        return SHENG_CPU_MASK_ALL;
    }
    const uint8_t init_level = (shed_mode == 2u) ? 2u : 1u;
    if (!st->active) {
        (void)d1_hot_cores;
        if (framing && d2_busy_pm >= 500u && d2_clipped) {
            st->active = init_level;
            st->stage2_clip_armed = 0u;
            st->hold_ns = 1000000000ull;
            st->stage2_clip_ns = 0ull;
            st->stage2_hold_ns = (init_level == 2u) ? 1500000000ull : 0ull;
            return (st->active >= 2u) ? SHENG_CPU_MASK_SHED_A710_2 : SHENG_CPU_MASK_SHED_A710_1;
        }
        return SHENG_CPU_MASK_ALL;
    }
    if (framing && d2_busy_pm >= 400u) {
        st->hold_ns = 1000000000ull;
        if (shed_mode == 2u) {
            st->active = 2u;
            st->stage2_clip_armed = 0u;
            st->stage2_clip_ns = 0ull;
            st->stage2_hold_ns = 1500000000ull;
            return SHENG_CPU_MASK_SHED_A710_2;
        }
        if (shed_mode == 1u) {
            st->active = 1u;
            st->stage2_clip_armed = 0u;
            st->stage2_clip_ns = 0ull;
            st->stage2_hold_ns = 0ull;
            return SHENG_CPU_MASK_SHED_A710_1;
        }
        if (st->active == 1u) {
            if (d2_stage2_clip) {
                if (!st->stage2_clip_armed) {
                    st->stage2_clip_armed = 1u;
                } else if (dt_ns >= 800000000ull - st->stage2_clip_ns) {
                    st->active = 2u;
                    st->stage2_clip_armed = 0u;
                    st->stage2_clip_ns = 0ull;
                    st->stage2_hold_ns = 1500000000ull;
                    return SHENG_CPU_MASK_SHED_A710_2;
                } else {
                    st->stage2_clip_ns += dt_ns;
                }
            } else {
                st->stage2_clip_armed = 0u;
                st->stage2_clip_ns = st->stage2_clip_ns > dt_ns ? st->stage2_clip_ns - dt_ns : 0ull;
            }
            return SHENG_CPU_MASK_SHED_A710_1;
        }
        if (d2_stage2_clip || d2_clipped) {
            st->stage2_hold_ns = 1500000000ull;
            return SHENG_CPU_MASK_SHED_A710_2;
        }
        if (st->stage2_hold_ns > dt_ns) {
            st->stage2_hold_ns -= dt_ns;
            return SHENG_CPU_MASK_SHED_A710_2;
        }
        st->active = 1u;
        st->stage2_clip_armed = 0u;
        st->stage2_clip_ns = 0ull;
        st->stage2_hold_ns = 0ull;
        return SHENG_CPU_MASK_SHED_A710_1;
    }
    st->stage2_clip_armed = 0u;
    st->stage2_clip_ns = 0ull;
    if (shed_mode >= 3u && st->active >= 2u) {
        if (st->stage2_hold_ns > dt_ns) {
            st->stage2_hold_ns -= dt_ns;
        } else {
            st->active = 1u;
            st->stage2_hold_ns = 0ull;
        }
    }
    if (st->hold_ns > dt_ns) {
        st->hold_ns -= dt_ns;
        return (st->active >= 2u) ? SHENG_CPU_MASK_SHED_A710_2 : SHENG_CPU_MASK_SHED_A710_1;
    }
    st->active = 0u;
    st->hold_ns = 0ull;
    st->stage2_hold_ns = 0ull;
    return SHENG_CPU_MASK_ALL;
}

static inline uint32_t sheng_gold_shed_update_ex(
    struct sheng_gold_shed_state *st,
    unsigned shed_mode,
    int ready,
    int framing,
    uint32_t d2_busy_pm,
    int d2_clipped,
    int d2_stage2_clip,
    unsigned d1_hot_cores,
    uint32_t pressure_level,
    uint64_t dt_ns,
    uint32_t d1_sum_busy)
{
    /* Release parked Gold cores immediately on genuine multi-core Gold demand (#62). */
    if (d1_sum_busy >= 2200u) {
        if (st) {
            st->active = 0u;
            st->stage2_clip_armed = 0u;
            st->hold_ns = 0ull;
            st->stage2_clip_ns = 0ull;
            st->stage2_hold_ns = 0ull;
        }
        return SHENG_CPU_MASK_ALL;
    }
    return sheng_gold_shed_update(st, shed_mode, ready, framing, d2_busy_pm,
                                  d2_clipped, d2_stage2_clip, d1_hot_cores, pressure_level, dt_ns);
}

/* GPU DCVS thermal ceiling state with 2 C hysteresis (Adreno 740 OPP 1..8: 220..680 MHz). */
struct sheng_gpu_thermal_state {
    uint8_t tier;
};

static inline unsigned sheng_gpu_thermal_cap_level(
    struct sheng_gpu_thermal_state *st,
    int32_t gpu_mc,
    uint32_t pressure_level,
    unsigned top_level,
    int thermal_enabled)
{
    unsigned cap = top_level < 1u ? 1u : top_level;
    if (thermal_enabled && st) {
        static const int32_t kTrips[3] SHENG_THERMAL_RO_CONST = {80000, 84000, 88000};
        static const uint8_t kTierCap[4] SHENG_THERMAL_RO_CONST = {8u, 7u, 6u, 5u};
        static const int32_t kHyst = 2000;
        unsigned tier = st->tier;
        if (gpu_mc != THERMAL_NONE) {
            tier = 0u;
            for (unsigned t = 0u; t < 3u; ++t) {
                const int32_t thr = st->tier > t ? kTrips[t] - kHyst : kTrips[t];
                if (gpu_mc < thr) break;
                tier = t + 1u;
            }
        }
        st->tier = (uint8_t)tier;
        if (kTierCap[tier] < cap) cap = kTierCap[tier];
        if (pressure_level == 3u && cap > 4u) cap = 4u;
    }
    /* Always enforce SLEEPING (4) safety clamp even when the progressive GPU thermal curve is disabled. */
    if (pressure_level >= 4u && cap > 1u) cap = 1u;
    return cap < 1u ? 1u : cap;
}

/* D7 (#60): Decoupled single-domain CPU failsafe cap (%) when snapshot or domain sensor is missing.
 * Never affects GPU domain. */
static inline uint32_t nuwa_thermal_cpu_domain_failsafe_pct(
    unsigned domain,
    int32_t domain_mc,
    int snapshot_valid)
{
    if (snapshot_valid && domain_mc != THERMAL_NONE) {
        return 100u;
    }
    return (domain == 0u) ? 75u : 70u;
}

/* D7 (#60): Decoupled GPU thermal ceiling. Single-domain GPU sensor failure triggers GPU-only
 * failsafe (OPP 5) without dragging CPU clocks down; board-level pressure only overrides at L3+. */
static inline unsigned nuwa_thermal_gpu_domain_cap_level_decoupled(
    struct sheng_gpu_thermal_state *st,
    int32_t gpu_mc,
    uint32_t pressure_level,
    unsigned top_level,
    int thermal_enabled,
    int snapshot_valid)
{
    const unsigned effective_pressure = (pressure_level >= 3u) ? pressure_level : 0u;
    if (thermal_enabled && (!snapshot_valid || gpu_mc == THERMAL_NONE)) {
        unsigned cap = (top_level >= 5u) ? 5u : (top_level < 1u ? 1u : top_level);
        if (effective_pressure == 3u && cap > 4u) cap = 4u;
        if (effective_pressure >= 4u && cap > 1u) cap = 1u;
        return cap;
    }
    return sheng_gpu_thermal_cap_level(st, gpu_mc, effective_pressure, top_level, thermal_enabled);
}

/* Decide GPU OPP level for one DCVS window; thermal_cap always overrides floor, touch boost, and wake boost. */
struct sheng_gpu_dcvs_decision {
    unsigned want;
    unsigned reason;
    unsigned down;
    int rested;
};

static inline unsigned sheng_gpu_level_for_mhz(const uint32_t *mhz_table, unsigned top_level, uint64_t mhz)
{
    unsigned l = 1u;
    while (l < top_level && mhz_table[l] < mhz) ++l;
    return l;
}

static inline struct sheng_gpu_dcvs_decision sheng_gpu_dcvs_decide(
    const uint32_t *mhz_table,
    unsigned top_level,
    unsigned cur,
    unsigned floor,
    unsigned active_floor,
    unsigned thermal_cap,
    unsigned down,
    unsigned hold,
    uint64_t sum_busy,
    uint64_t sum_ns,
    uint64_t run_ns,
    uint64_t need,
    uint64_t peak,
    uint64_t quiet_ns,
    int light_active,
    int span_active,
    int display_bound,
    int touch_boost,
    int wake_boost)
{
    struct sheng_gpu_dcvs_decision out = {cur, 0u, down, 0};
    /* Demand-gated display wake (#62, aligned with fuxi/pubglite55):
     * ignore 0-3% idle redraws while boosting immediately on genuine non-touch frames. */
    const int demand_for_wake = touch_boost ||
        (sum_ns > 0ull && sum_busy * 1000ull >= sum_ns * 80ull) ||
        (sum_busy >= 4000000ull);
    const int eff_display_bound = display_bound && demand_for_wake;
    if (sum_ns && (sum_busy * 100ull >= sum_ns * 65ull || run_ns >= 32000000ull || eff_display_bound)) {
        out.want = top_level;
        out.reason = 1u;
        out.down = 0u;
    } else {
        const unsigned need_lvl = sheng_gpu_level_for_mhz(mhz_table, top_level, (need * 125ull) / 100ull);
        const unsigned mid_floor = (sum_ns && sum_busy * 100ull >= sum_ns * 45ull && top_level >= 6u) ? 6u : 0u;
        const unsigned want_up = need_lvl > mid_floor ? need_lvl : mid_floor;
        if (want_up > cur) {
            out.want = want_up;
            out.reason = 2u;
            out.down = 0u;
        } else if (light_active || span_active) {
            const unsigned min_active = light_active ? active_floor : floor;
            if (cur < min_active) {
                out.want = min_active;
                out.reason = 2u;
                out.down = 0u;
            } else if (cur > min_active && peak * 100ull <= (uint64_t)mhz_table[cur - 1u] * 85ull) {
                out.down = down + 1u;
                if (out.down >= 8u + hold) {
                    out.want = cur - 1u;
                    out.reason = 3u;
                }
            } else {
                out.down = 0u;
            }
        } else {
            if (quiet_ns >= 400000000ull) {
                out.want = floor;
                out.reason = 4u;
                out.rested = 1;
                out.down = 0u;
            }
        }
    }
    if (touch_boost) {
        out.want = top_level;
        out.reason = 5u;
        out.down = 0u;
    } else if (wake_boost && demand_for_wake) {
        const uint64_t wake_mhz = (uint64_t)mhz_table[cur] * 2ull > 578ull ? (uint64_t)mhz_table[cur] * 2ull : 578ull;
        const unsigned wake = sheng_gpu_level_for_mhz(mhz_table, top_level, wake_mhz);
        if (out.want < wake) {
            out.want = wake;
            out.reason = 6u;
            out.down = 0u;
        }
    }
    if (out.want < floor) {
        out.want = floor;
        out.reason = 7u;
        out.down = 0u;
    }
    if (thermal_cap >= 1u && out.want > thermal_cap) {
        out.want = thermal_cap;
        out.reason = 3u;
    }
    return out;
}

/* Wave 3 (#35): Smooth thermal pressure level slew with 2-sample debounce for L1..2 rise,
 * 500 ms cooldown step-down (-1 level), and zero-delay jump for L3+ safety emergencies. */
static inline uint32_t nuwa_thermal_level_slew_step(
    uint32_t current_level,
    uint32_t raw_level,
    uint32_t *pending_level,
    uint32_t *pending_count,
    uint64_t *last_drop_ms,
    uint64_t now_ms)
{
    if (raw_level >= 3u && raw_level >= current_level) {
        if (pending_level) *pending_level = raw_level;
        if (pending_count) *pending_count = 0u;
        return raw_level;
    }
    if (raw_level > current_level) {
        if (pending_level && pending_count) {
            if (*pending_level == raw_level) {
                (*pending_count)++;
            } else {
                *pending_level = raw_level;
                *pending_count = 1u;
            }
            if (*pending_count >= 2u) {
                *pending_count = 0u;
                return raw_level;
            }
            return current_level;
        }
        return raw_level;
    }
    if (pending_count) *pending_count = 0u;
    if (pending_level) *pending_level = raw_level;
    if (raw_level < current_level) {
        if (last_drop_ms && *last_drop_ms != 0ull && now_ms >= *last_drop_ms &&
            (now_ms - *last_drop_ms) < 500ull) {
            return current_level;
        }
        if (last_drop_ms) *last_drop_ms = now_ms;
        return current_level - 1u;
    }
    return current_level;
}

/* Wave 3 (#35): +/-1 OPP per 500 ms smooth cap glider (emergency drops immediately to target). */
static inline uint32_t nuwa_opp_cap_slew_step(
    uint32_t current_cap,
    uint32_t target_cap,
    uint32_t floor_opp,
    uint32_t top_opp,
    int emergency,
    uint64_t *last_step_ms,
    uint64_t now_ms)
{
    if (floor_opp > top_opp) floor_opp = top_opp;
    if (target_cap < floor_opp) target_cap = floor_opp;
    if (target_cap > top_opp) target_cap = top_opp;
    if (current_cap < floor_opp) current_cap = floor_opp;
    if (current_cap > top_opp) current_cap = top_opp;
    if (emergency && target_cap < current_cap) {
        if (last_step_ms) *last_step_ms = now_ms;
        return target_cap;
    }
    if (target_cap == current_cap) return current_cap;
    if (last_step_ms && *last_step_ms != 0ull && now_ms >= *last_step_ms &&
        (now_ms - *last_step_ms) < 500ull) {
        return current_cap;
    }
    if (last_step_ms) *last_step_ms = now_ms;
    return (target_cap < current_cap) ? (current_cap - 1u) : (current_cap + 1u);
}

/* Wave 3 (#35): Record a GPU DCVS sample, clearing stale history after a >=50 ms idle gap
 * so the first active frame's busy% is never diluted by idle polling windows. */
static inline void nuwa_gpu_dcvs_span_record(
    uint64_t *busy_hist,
    uint64_t *ns_hist,
    unsigned hist_len,
    unsigned *hist_idx,
    uint64_t span_ns,
    uint64_t busy_ns)
{
    if (!busy_hist || !ns_hist || !hist_idx || hist_len == 0u) return;
    if (span_ns >= 50000000ull) {
        for (unsigned i = 0u; i < hist_len; ++i) {
            busy_hist[i] = 0ull;
            ns_hist[i] = 16000000ull;
        }
        *hist_idx = 0u;
    }
    if (busy_ns > span_ns) busy_ns = span_ns;
    const unsigned idx = (*hist_idx) % hist_len;
    busy_hist[idx] = busy_ns;
    ns_hist[idx] = span_ns ? span_ns : 16000000ull;
    *hist_idx = (idx + 1u) % hist_len;
}

#endif

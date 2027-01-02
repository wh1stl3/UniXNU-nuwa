/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C SM8550 (nuwa) touch boost, heavy-framing relaxation, L3 tier, and active
 * quiet-idle policy helpers ported from iOS 16 milestone (77defc7:package/nuwa-gpu/NuwaCpuFreqPolicy.h).
 * Shared between CpuFreqProbe.cpp and host unit tests. Nothing here touches hardware registers. */
#ifndef NUWA_CPU_FREQ_POLICY_H
#define NUWA_CPU_FREQ_POLICY_H

#include <stdint.h>

/* Active touch/scroll floor & cooldown windows (iola1999 K90 gentle touch + half-frame rush, #62). */
#define NUWA_CPUFREQ_TOUCH_FLOOR_PCT     60u           /* ~1681 MHz gentle d1 start on touch (#62) */
#define NUWA_CPUFREQ_RUSH_FLOOR_PCT      75u           /* 75% floor on 50% half-frame rush / overrun (#62) */
#define NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT  50u
#define NUWA_CPUFREQ_TOUCH_BOOST_MS      500u          /* 500 ms touch boost window (#43) */
#define NUWA_CPUFREQ_COOLDOWN_NS         350000000ULL  /* 350 ms post-touch cooldown bound to real touch end (#62) */
#define NUWA_CPUFREQ_FRAME_IDLE_NS       250000000ULL  /* >= 250 ms without display flips before quiet idle */
#define NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS 200000000ULL  /* hold OPP >= 200 ms while display is actively flipping */
#define NUWA_CPUFREQ_IDLE_DOWN_HOLD_NS   64000000ULL   /* fast step-down only once screen is genuinely static */
#define NUWA_CPUFREQ_RAMP_TOP_PM         700u          /* >= 70% busy jumps straight to non-turbo max (#62) */
#define NUWA_CPUFREQ_RAMP_SCALE_PCT      150u          /* 1.50x utilization headroom (#62) */
#define NUWA_CPUFREQ_D0_HID_FLOOR_PCT    75u           /* desktop HID burst lifts A510 (d0) to 75% (#62) */
#define NUWA_CPUFREQ_UFS_COLD_BOOST_NS   2000000000ULL /* 2000 ms HyperOS LAUNCH window (#62) */
#define NUWA_CPUFREQ_UFS_TOUCH_WIN_NS    3000000000ULL /* 3 s post-touch window for UFS cold-start boost */
#define NUWA_CPUFREQ_UFS_COLD_MIN_READS  8ULL          /* Avoid background daemon tiny reads pinning LAUNCH */
#define NUWA_CPUFREQ_UFS_COLD_MIN_BYTES  1048576ULL    /* 1 MiB with recent touch */
#define NUWA_CPUFREQ_UFS_COLD_BURST_B    4194304ULL    /* 4 MiB unconditional burst */

/* ---------- HyperOS OS4.0.2.0 1:1 alignment constants (#62) ---------- */
#define NUWA_HYPEROS_TAP_BOOST_NS        100000000ULL  /* input_boost: 100 ms Little-only */
#define NUWA_HYPEROS_TAP_D0_KHZ          1324800u      /* 1228-1382 MHz Little-only tap boost */
#define NUWA_HYPEROS_SCROLL_LIGHT_KHZ    1000000u      /* Light scroll L/B/P = 1000/1000/1000 MHz */
#define NUWA_HYPEROS_SCROLL_HEAVY_D0_KHZ 1100000u      /* Heavy scroll L = 1100 MHz */
#define NUWA_HYPEROS_SCROLL_HEAVY_D1_KHZ 1555200u      /* Heavy scroll B = 1555.2 MHz (OPP v11, <=84 slow) */
#define NUWA_HYPEROS_SCROLL_HEAVY_D2_KHZ 1300000u      /* Heavy scroll P = 1300 MHz */
#define NUWA_HYPEROS_DRAG_BOOST_NS       400000000ULL  /* <= 400 ms drag/transition burst */
#define NUWA_HYPEROS_GPU_RAIL_SCROLL_NS  475000000ULL  /* GPU_FORCE_RAIL_ON = 475 ms on heavy scroll */
#define NUWA_HYPEROS_GPU_RAIL_LAUNCH_NS  2000000000ULL /* GPU_DISABLE = 2000 ms on app cold launch */
#define NUWA_HYPEROS_POWERKEY_BOOST_NS   400000000ULL  /* powerkey_boost = 400 ms */
#define NUWA_HYPEROS_POWERKEY_D0_KHZ     1785600u      /* L = 1785 MHz */
#define NUWA_HYPEROS_POWERKEY_D1_KHZ     2592000u      /* B = 2592 MHz */
#define NUWA_HYPEROS_POWERKEY_D2_KHZ     2476800u      /* P = 2476 MHz */
#define NUWA_HYPEROS_DDRPRIME_FLOOR_KHZ  1500000u      /* ddrprime floor = 1500 MHz */
#define NUWA_HYPEROS_DDRPRIME_CEIL_KHZ   2726000u      /* ddrprime ceil  = 2726 MHz */
#define NUWA_HYPEROS_DDRPRIME_SCALE_PCT  25u           /* ddrprime freq_scale_pct = 25% */
#define NUWA_HYPEROS_DDRPRIME_BUSY_PM    350u          /* Prime active threshold (aligned with up_migrate=35) */
#define NUWA_CPUFREQ_DOWN_HOLD_D2_IDLE_NS   5000000ULL /* Prime (d2) fastest drop: 5 ms */
#define NUWA_CPUFREQ_DOWN_HOLD_D1_IDLE_NS  10000000ULL /* Big   (d1) medium  drop: 10 ms */
#define NUWA_CPUFREQ_DOWN_HOLD_D0_IDLE_NS  20000000ULL /* Little(d0) slowest drop: 20 ms */
#define NUWA_CPUFREQ_DOWN_HOLD_D2_ACT_NS   48000000ULL /* Active Prime drop: 48 ms */
#define NUWA_CPUFREQ_DOWN_HOLD_D1_ACT_NS   96000000ULL /* Active Big   drop: 96 ms */
#define NUWA_CPUFREQ_DOWN_HOLD_D0_ACT_NS  144000000ULL /* Active Little drop: 144 ms */

/* Touch gesture classification for Tap vs Scroll separation. */
enum nuwa_touch_boost_mode {
    NUWA_TOUCH_NONE         = 0,
    NUWA_TOUCH_TAP          = 1,
    NUWA_TOUCH_SCROLL_LIGHT = 2,
    NUWA_TOUCH_SCROLL_HEAVY = 3,
};

struct nuwa_touch_gesture_tracker {
    uint32_t active;
    int32_t  start_x;
    int32_t  start_y;
    int32_t  prev_x;
    int32_t  prev_y;
    uint32_t move_frames;
    uint32_t mode;
};

static inline void nuwa_touch_gesture_reset(struct nuwa_touch_gesture_tracker *tr)
{
    if (!tr) return;
    tr->active = 0u;
    tr->start_x = 0;
    tr->start_y = 0;
    tr->prev_x = 0;
    tr->prev_y = 0;
    tr->move_frames = 0u;
    tr->mode = (uint32_t)NUWA_TOUCH_NONE;
}

static inline enum nuwa_touch_boost_mode nuwa_touch_gesture_step(
    struct nuwa_touch_gesture_tracker *tr,
    unsigned count,
    int32_t x,
    int32_t y)
{
    if (!tr) return NUWA_TOUCH_NONE;
    if (count == 0u) {
        tr->active = 0u;
        tr->move_frames = 0u;
        tr->mode = (uint32_t)NUWA_TOUCH_NONE;
        return NUWA_TOUCH_NONE;
    }
    if (!tr->active) {
        tr->active = 1u;
        tr->start_x = x;
        tr->start_y = y;
        tr->prev_x = x;
        tr->prev_y = y;
        tr->move_frames = 0u;
        tr->mode = (uint32_t)NUWA_TOUCH_TAP;
        return NUWA_TOUCH_TAP;
    }
    const int64_t dx_s = (int64_t)x - (int64_t)tr->start_x;
    const int64_t dy_s = (int64_t)y - (int64_t)tr->start_y;
    const int64_t dx_p = (int64_t)x - (int64_t)tr->prev_x;
    const int64_t dy_p = (int64_t)y - (int64_t)tr->prev_y;
    const uint64_t span = (uint64_t)(dx_s < 0 ? -dx_s : dx_s) + (uint64_t)(dy_s < 0 ? -dy_s : dy_s);
    const uint64_t step = (uint64_t)(dx_p < 0 ? -dx_p : dx_p) + (uint64_t)(dy_p < 0 ? -dy_p : dy_p);
    tr->prev_x = x;
    tr->prev_y = y;
    if (step >= 20ULL && tr->move_frames < 1000u) tr->move_frames++;
    if (span >= 800ULL || step >= 220ULL) {
        tr->mode = (uint32_t)NUWA_TOUCH_SCROLL_HEAVY;
    } else if (tr->mode < (uint32_t)NUWA_TOUCH_SCROLL_LIGHT &&
               (span >= 120ULL || (tr->move_frames >= 2u && step >= 40ULL))) {
        tr->mode = (uint32_t)NUWA_TOUCH_SCROLL_LIGHT;
    }
    return (enum nuwa_touch_boost_mode)tr->mode;
}

/* HyperOS OS4.0.2.0 1:1 per-domain minimum frequency floor (kHz). */
static inline uint32_t nuwa_cpufreq_hyperos_floor_khz(
    unsigned domain,
    enum nuwa_touch_boost_mode touch_mode,
    int powerkey_active,
    int launch_active,
    int heavy_framing,
    int rush_or_overrun,
    int display_on,
    int prime_parked,
    uint32_t domain_max_khz,
    uint64_t since_scroll_end_ns)
{
    if (!display_on) return 0u;
    if (domain == 2u && prime_parked) return 0u;
    uint32_t floor_khz = 0u;
    if (powerkey_active) {
        const uint32_t pk = (domain == 0u) ? NUWA_HYPEROS_POWERKEY_D0_KHZ
                          : (domain == 1u) ? NUWA_HYPEROS_POWERKEY_D1_KHZ
                                           : NUWA_HYPEROS_POWERKEY_D2_KHZ;
        if (pk > floor_khz) floor_khz = pk;
    }
    if (launch_active && domain_max_khz > floor_khz) {
        floor_khz = domain_max_khz;
    }
    if (touch_mode == NUWA_TOUCH_TAP) {
        /* Tap lifts ONLY Little (d0) to 1228-1382 MHz for 100 ms; NEVER lifts Big/Prime. */
        if (domain == 0u && NUWA_HYPEROS_TAP_D0_KHZ > floor_khz) {
            floor_khz = NUWA_HYPEROS_TAP_D0_KHZ;
        }
    } else if (touch_mode == NUWA_TOUCH_SCROLL_LIGHT) {
        if (NUWA_HYPEROS_SCROLL_LIGHT_KHZ > floor_khz) {
            floor_khz = NUWA_HYPEROS_SCROLL_LIGHT_KHZ;
        }
    } else if (touch_mode == NUWA_TOUCH_SCROLL_HEAVY) {
        const uint32_t hs = (domain == 0u) ? NUWA_HYPEROS_SCROLL_HEAVY_D0_KHZ
                          : (domain == 1u) ? NUWA_HYPEROS_SCROLL_HEAVY_D1_KHZ
                                           : NUWA_HYPEROS_SCROLL_HEAVY_D2_KHZ;
        if (hs > floor_khz) floor_khz = hs;
    }
    if (domain > 0u) {
        if (heavy_framing) {
            const uint32_t hf = (uint32_t)(((uint64_t)domain_max_khz * 50ULL) / 100ULL);
            if (hf > floor_khz) floor_khz = hf;
        } else if (touch_mode == NUWA_TOUCH_NONE && since_scroll_end_ns < NUWA_CPUFREQ_COOLDOWN_NS) {
            /* Cooldown applies ONLY after real scroll, NEVER after short tap. */
            const uint32_t cd = (uint32_t)(((uint64_t)domain_max_khz * NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT) / 100ULL);
            if (cd > floor_khz) floor_khz = cd;
        }
        if (rush_or_overrun) {
            const uint32_t rf = (uint32_t)(((uint64_t)domain_max_khz * NUWA_CPUFREQ_RUSH_FLOOR_PCT) / 100ULL);
            if (rf > floor_khz) floor_khz = rf;
        }
    }
    return floor_khz;
}

/* ddrprime linkage: scale DDR tier proportionally when Prime is active (1500..2726 MHz, 25%). */
static inline uint32_t nuwa_cpufreq_ddrprime_min_tier(
    uint32_t prime_khz,
    uint32_t prime_busy_pm,
    int prime_parked,
    int display_on)
{
    if (!display_on || prime_parked ||
        prime_khz < NUWA_HYPEROS_DDRPRIME_FLOOR_KHZ ||
        prime_busy_pm < NUWA_HYPEROS_DDRPRIME_BUSY_PM) {
        return 0u;
    }
    uint32_t clamped = prime_khz;
    if (clamped > NUWA_HYPEROS_DDRPRIME_CEIL_KHZ) clamped = NUWA_HYPEROS_DDRPRIME_CEIL_KHZ;
    const uint32_t scaled_khz = (clamped * NUWA_HYPEROS_DDRPRIME_SCALE_PCT) / 100u;
    if (scaled_khz >= 600000u && prime_busy_pm >= 600u) return 2u;
    return 1u;
}

/* HyperOS bus (L3/DDR) minimum tier: tap=0, scroll_light/heavy/powerkey>=1, launch=2. */
static inline uint32_t nuwa_cpufreq_hyperos_bus_min_tier(
    enum nuwa_touch_boost_mode touch_mode,
    int powerkey_active,
    int launch_active,
    uint32_t ddrprime_tier)
{
    uint32_t tier = ddrprime_tier;
    if (launch_active) return 2u;
    if (powerkey_active ||
        touch_mode == NUWA_TOUCH_SCROLL_HEAVY ||
        touch_mode == NUWA_TOUCH_SCROLL_LIGHT) {
        if (tier < 1u) tier = 1u;
    }
    return tier;
}

/* Asymmetric 3-cluster down-hold hysteresis: Prime (d2) < Big (d1) < Little (d0). */
static inline uint64_t nuwa_cpufreq_domain_down_hold_ns(
    unsigned domain,
    int display_on,
    int scroll_or_launch,
    int heavy_framing,
    int frame_idle_250ms)
{
    const int active = display_on && (scroll_or_launch || heavy_framing || !frame_idle_250ms);
    if (domain == 2u) return active ? NUWA_CPUFREQ_DOWN_HOLD_D2_ACT_NS : NUWA_CPUFREQ_DOWN_HOLD_D2_IDLE_NS;
    if (domain == 1u) return active ? NUWA_CPUFREQ_DOWN_HOLD_D1_ACT_NS : NUWA_CPUFREQ_DOWN_HOLD_D1_IDLE_NS;
    return active ? NUWA_CPUFREQ_DOWN_HOLD_D0_ACT_NS : NUWA_CPUFREQ_DOWN_HOLD_D0_IDLE_NS;
}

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
 * - d2 parked: 0% (never falls into d0 floor branch, #63 P1-3)
 * - d1/d2: gentle 50% heavy_framing / 55% touch boost start (~1401-1541 MHz on d1, #62),
 *   lifted to 75% on 50% half-frame rush or 32 ms overrun (#62).
 * - Cooldown 50% is strictly anchored to `since_touch_end_ns` (real touch/boost end timestamp),
 *   never renewed by busy[d] < 300 so bright-screen idle drops cleanly to min OPP (#62). */
static inline uint32_t nuwa_cpufreq_domain_floor_pct_ex(
    unsigned domain,
    int heavy_framing,
    int boost,
    int rush_or_overrun,
    int display_on,
    int prime_parked,
    uint64_t since_touch_end_ns)
{
    if (domain == 0u || (domain == 2u && prime_parked)) return 0u;
    uint32_t pct = 0u;
    if (heavy_framing) {
        pct = 50u;
    }
    if (boost) {
        if (pct < NUWA_CPUFREQ_TOUCH_FLOOR_PCT) pct = NUWA_CPUFREQ_TOUCH_FLOOR_PCT;
    } else if (display_on && since_touch_end_ns < NUWA_CPUFREQ_COOLDOWN_NS) {
        if (pct < NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT) pct = NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT;
    }
    if (display_on && rush_or_overrun) {
        if (pct < NUWA_CPUFREQ_RUSH_FLOOR_PCT) pct = NUWA_CPUFREQ_RUSH_FLOOR_PCT;
    }
    return pct;
}

static inline uint32_t nuwa_cpufreq_domain_floor_pct(
    unsigned domain,
    int heavy_framing,
    int boost,
    int display_on,
    uint64_t since_touch_end_ns)
{
    return nuwa_cpufreq_domain_floor_pct_ex(
        domain, heavy_framing, boost, 0, display_on, 0, since_touch_end_ns);
}

static inline int nuwa_cpufreq_should_apply_d0_floor(unsigned domain)
{
    return domain == 0u ? 1 : 0;
}

/* SM8550 ACV perfmode vote: only Tier 2 (68.8 GB/s) requests ACV=8; Tier 1 stays 0 (#62). */
static inline uint32_t nuwa_cpufreq_acv_vote(uint32_t tier)
{
    return (tier >= 2u) ? 8u : 0u;
}

/* CPU ramp target frequency (kHz): >= 70% busy returns UINT32_MAX (non-turbo max);
 * otherwise 1.50x proportional headroom (#62). */
static inline uint32_t nuwa_cpufreq_ramp_need_khz(uint32_t cur_khz, uint32_t busy_pm)
{
    if (busy_pm >= NUWA_CPUFREQ_RAMP_TOP_PM) return 0xffffffffu;
    const uint64_t need = ((uint64_t)cur_khz * (uint64_t)busy_pm * (uint64_t)NUWA_CPUFREQ_RAMP_SCALE_PCT) / 100000ULL;
    return (need > 0xffffffffULL) ? 0xffffffffu : (uint32_t)need;
}

/* Desktop HID burst floor for d0 (A510, independent VDD_APC0 rail): 75% during
 * non-heavy desktop touch so synchronous XPC daemons do not stall clicks (#62). */
static inline uint32_t nuwa_cpufreq_d0_hid_floor_pct(
    int enabled,
    int boost,
    int display_on,
    int heavy_framing,
    uint32_t pressure_level)
{
    if (!enabled || !boost || !display_on || heavy_framing || pressure_level != 0u) return 0u;
    return NUWA_CPUFREQ_D0_HID_FLOOR_PCT;
}

/* Non-snowballing UFS read-triggered short cold-start boost (#62, adapted from enuma).
 * Returns 1 while cold-start boost is active. */
static inline int nuwa_cpufreq_ufs_cold_boost_step(
    uint64_t *until_ns,
    uint64_t now_ns,
    uint64_t last_touch_ns,
    uint64_t read_delta,
    uint64_t byte_delta,
    int display_on,
    uint32_t pressure_level)
{
    if (!until_ns) return 0;
    if (!display_on || pressure_level >= 2u) {
        *until_ns = 0ULL;
        return 0;
    }
    const int recent_touch = (last_touch_ns != 0ULL && now_ns >= last_touch_ns &&
                              (now_ns - last_touch_ns) <= NUWA_CPUFREQ_UFS_TOUCH_WIN_NS);
    const int trigger = (recent_touch && (read_delta >= NUWA_CPUFREQ_UFS_COLD_MIN_READS ||
                                          byte_delta >= NUWA_CPUFREQ_UFS_COLD_MIN_BYTES)) ||
                        (byte_delta >= NUWA_CPUFREQ_UFS_COLD_BURST_B);
    if (trigger && now_ns >= *until_ns) {
        *until_ns = now_ns + NUWA_CPUFREQ_UFS_COLD_BOOST_NS;
    }
    return (*until_ns != 0ULL && now_ns < *until_ns) ? 1 : 0;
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

/* Cluster-aggregated utilization in per-mille (capped at 1000).
 * Prevents single-threaded cold-start loads migrating across cores in a cluster
 * from reading as a low single-core max and spiraling down CPU/DDR clocks. */
static inline uint32_t nuwa_cpufreq_cluster_util_pm(
    const uint32_t *cpu_busy_pm,
    unsigned first_cpu,
    unsigned cpu_count)
{
    if (!cpu_busy_pm || cpu_count == 0u) return 0u;
    uint32_t sum = 0u;
    for (unsigned i = 0u; i < cpu_count; ++i) {
        sum += cpu_busy_pm[first_cpu + i];
        if (sum >= 1000u) return 1000u;
    }
    return sum;
}

/* True 32 ms time-indexed sliding window for UI quantum expiries (P0-3).
 * Triggers short burst retention when >= 2 expiries occur inside 32 ms AND
 * big/prime cluster load exceeds gate (immune to 4/8/16/40 ms poll cadence). */
#define NUWA_QEXP_WINDOW_TICKS  4u
#define NUWA_QEXP_RING_CAP     16u
#define NUWA_QEXP_WINDOW_NS    32000000ULL
#define NUWA_QEXP_BURST_THRESH  2u
#define NUWA_QEXP_D1_GATE_PM    350u
#define NUWA_QEXP_D2_GATE_PM    300u

struct nuwa_qexp_window {
    uint64_t ts_ns[NUWA_QEXP_RING_CAP];
    uint32_t cnt[NUWA_QEXP_RING_CAP];
    uint32_t idx;
    uint64_t last_ns;
};

static inline void nuwa_qexp_window_reset(struct nuwa_qexp_window *w)
{
    if (!w) return;
    for (unsigned i = 0u; i < NUWA_QEXP_RING_CAP; ++i) {
        w->ts_ns[i] = 0ULL;
        w->cnt[i] = 0u;
    }
    w->idx = 0u;
    w->last_ns = 0ULL;
}

static inline int nuwa_qexp_window_step_ns(
    struct nuwa_qexp_window *w,
    uint64_t now_ns,
    uint32_t qexp_delta,
    int display_on,
    uint32_t d1_busy_pm,
    uint32_t d2_busy_pm)
{
    if (!w) return 0;
    if (!display_on || (w->last_ns != 0ULL && now_ns < w->last_ns)) {
        nuwa_qexp_window_reset(w);
        if (!display_on) return 0;
    }
    w->last_ns = now_ns;
    if (qexp_delta > 0u) {
        const uint32_t slot = w->idx & (NUWA_QEXP_RING_CAP - 1u);
        w->ts_ns[slot] = now_ns;
        w->cnt[slot] = qexp_delta;
        w->idx++;
    }
    uint32_t total = 0u;
    for (unsigned i = 0u; i < NUWA_QEXP_RING_CAP; ++i) {
        if (w->cnt[i] > 0u && w->ts_ns[i] != 0ULL && now_ns >= w->ts_ns[i] &&
            (now_ns - w->ts_ns[i]) < NUWA_QEXP_WINDOW_NS) {
            total += w->cnt[i];
        }
    }
    if (total >= NUWA_QEXP_BURST_THRESH &&
        (d1_busy_pm >= NUWA_QEXP_D1_GATE_PM || d2_busy_pm >= NUWA_QEXP_D2_GATE_PM)) {
        return 1;
    }
    return 0;
}

/* Backward-compatible wrapper advancing synthetic 8 ms steps for legacy unit tests. */
static inline int nuwa_qexp_window_step(
    struct nuwa_qexp_window *w,
    uint32_t qexp_delta,
    int display_on,
    uint32_t d1_busy_pm,
    uint32_t d2_busy_pm)
{
    if (!w) return 0;
    const uint64_t next_ns = (w->last_ns == 0ULL) ? 8000000ULL : (w->last_ns + 8000000ULL);
    return nuwa_qexp_window_step_ns(w, next_ns, qexp_delta, display_on, d1_busy_pm, d2_busy_pm);
}

/* Single-threaded cold-start saturation detector (Settings / dyld4 / APP_LIBRARY).
 * Prevents idle fallback and premature memBcm (MC0/SH0) tier drop when a single
 * main thread saturates Gold or Prime without concurrent GPU flips. */
static inline int nuwa_cpufreq_single_thread_busy(
    uint32_t d1_busy_pm,
    uint32_t d2_busy_pm)
{
    return (d1_busy_pm >= 700u || d2_busy_pm >= 650u) ? 1 : 0;
}

#endif /* NUWA_CPU_FREQ_POLICY_H */

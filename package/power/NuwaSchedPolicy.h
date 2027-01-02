/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaSchedPolicy.h — Pure C11 SM8550 (3+4+1: E=0..2, A715=3..4, A710=5..6,
 * X3 Prime=7) scheduling, dual-gate Prime admission, AST_QUANTUM up-migrate,
 * priority-tiered idle CPU rotation, Work Interval tracking, and connectivity
 * thread-group classification helpers.
 *
 * Adapted for SM8550 (nuwa / iOS 18.6.2 22G100) from:
 *   - nx789j patches/xnu-12377/sched-w46-upmigrate.patch
 *   - zz324 UniXNU-uke-clean-16k arm64-connectivity-tg-isolation.patch
 *   - iola1999 docs/plan/2026-12-20-thermal-clpc-design.md
 *   - enuma package/power/EnumaSchedPolicy.h (pattern reference; SM8550 masks)
 *
 * Zero XNU/IOKit/register dependencies; host-tested under ASan+UBSan.
 */
#ifndef NUWA_SCHED_POLICY_H
#define NUWA_SCHED_POLICY_H

#include <stdint.h>
#include <string.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* SM8550 3+4+1 CPU topology */
#define NUWA_CPU_E_FIRST       0u
#define NUWA_CPU_E_LAST        2u
#define NUWA_CPU_A715_FIRST    3u
#define NUWA_CPU_A715_LAST     4u
#define NUWA_CPU_A710_FIRST    5u
#define NUWA_CPU_A710_LAST     6u
#define NUWA_CPU_GOLD_FIRST    3u
#define NUWA_CPU_GOLD_LAST     6u
#define NUWA_CPU_PRIME         7u

#define NUWA_CPU_E_MASK        0x07ULL  /* CPUs 0..2: 3x Cortex-A510 */
#define NUWA_CPU_A715_MASK     0x18ULL  /* CPUs 3..4: 2x Cortex-A715 */
#define NUWA_CPU_A710_MASK     0x60ULL  /* CPUs 5..6: 2x Cortex-A710 */
#define NUWA_CPU_GOLD_MASK     0x78ULL  /* CPUs 3..6: 4x Gold */
#define NUWA_CPU_PRIME_BIT     (1ULL << NUWA_CPU_PRIME)

/* Priority thresholds (XNU 11417) */
#define NUWA_SCHED_BG_PRI          20u
#define NUWA_SCHED_BG_BURST_PRI    10u
#define NUWA_SCHED_DEFAULT_PRI     31u
#define NUWA_SCHED_FG_PRI          37u
#define NUWA_SCHED_UI_PRI          46u
#define NUWA_SCHED_KHOUSE_PRI      80u
#define NUWA_SCHED_RT_PRI          97u

/* Work Interval create_flags class nibbles (bsd/sys/work_interval.h) */
#define NUWA_WI_TYPE_MASK          (0xFUL << 28)
#define NUWA_WI_TYPE_CA_RENDER     (0x2UL << 28)
#define NUWA_WI_TYPE_CA_CLIENT     (0x3UL << 28)
#define NUWA_WI_TYPE_HID_DELIVERY  (0x4UL << 28)
#define NUWA_WI_TYPE_COMPOSITOR    (0x7UL << 28)

/* Work Interval continuous-frame tracker thresholds */
#define NUWA_WI_MIN_FRAME_NS       4000000ULL   /* 4 ms dedup floor */
#define NUWA_WI_MAX_FRAME_NS       50000000ULL  /* 50 ms run-gap ceiling (#62); 10 Hz clock (100 ms) never boosts */
#define NUWA_WI_RUN_CAP            16u
#define NUWA_WI_HALF_FRAME_PCT     50u          /* 50% frame budget (~4.17 ms at 120 Hz) half-frame rush (#62) */
#define NUWA_WI_RUSH_BOOST_NS      40000000ULL  /* 40 ms rush window covering ~5 frames (smooth inertia, #62) */
#define NUWA_WI_OVERRUN_PCT        85u
#define NUWA_WI_OVERRUN_BOOST_NS   32000000ULL  /* 32 ms instant boost on overdue frame */
#define NUWA_WI_COMPUTE_BURST_NS   300000000ULL /* 300 ms burst TTL */
#define NUWA_WI_TOUCH_BOOST_NS     580000000ULL /* 580 ms touch boost TTL (covers 550 ms fling inertia) */

/* ---------- Background Prime isolation ---------- */

static inline bool nuwa_prime_bg_blocked(uint32_t eff_pri, bool bg_iso_en, bool burst_active)
{
    if (!bg_iso_en || eff_pri >= NUWA_SCHED_RT_PRI) {
        return false;
    }
    const uint32_t ceiling = burst_active ? NUWA_SCHED_BG_BURST_PRI : NUWA_SCHED_BG_PRI;
    return eff_pri <= ceiling;
}

/* ---------- X3 Prime dual-gate admission ---------- */

/*
 * role: 0=other, 1=FG, 2=UI-critical TG, 3=GPU render.
 * Gate 1 (interactive: touch_boost || gpu_lease): admit eff_pri >= 37 (or role >= 1).
 * Gate 2 (sustained bright compute burst >= 40 ms): admit eff_pri in [31, 79].
 * Panel-dark hard invariant: NEVER admit non-RT (< 97) to Prime 7 while panel is dark.
 */
static inline bool nuwa_prime_dual_gate_pick(uint32_t eff_pri,
                                             uint32_t role,
                                             bool panel_dark,
                                             bool touch_boost,
                                             bool gpu_lease,
                                             bool compute_burst,
                                             bool bg_iso_en,
                                             bool prime_idle)
{
    if (!prime_idle) {
        return false;
    }
    if (eff_pri >= NUWA_SCHED_RT_PRI) {
        return true;
    }
    if (panel_dark) {
        return false;
    }
    const bool burst_active = touch_boost || gpu_lease || compute_burst;
    if (nuwa_prime_bg_blocked(eff_pri, bg_iso_en, burst_active)) {
        return false;
    }
    if (role >= 3u) {
        return true;
    }
    if ((touch_boost || gpu_lease) && (eff_pri >= NUWA_SCHED_FG_PRI || role >= 1u)) {
        return true;
    }
    if (compute_burst && eff_pri >= NUWA_SCHED_DEFAULT_PRI && eff_pri < NUWA_SCHED_KHOUSE_PRI) {
        return true;
    }
    return false;
}

/* ---------- choose_processor() idle-hint override ---------- */

static inline bool nuwa_prime_should_override_hint(uint32_t hint_cpu,
                                                   uint64_t avail_idle,
                                                   uint32_t eff_pri,
                                                   uint32_t role,
                                                   bool panel_dark,
                                                   bool touch_boost,
                                                   bool gpu_lease,
                                                   bool compute_burst,
                                                   bool bg_iso_en)
{
    if (hint_cpu != NUWA_CPU_PRIME) {
        return false;
    }
    if (eff_pri >= NUWA_SCHED_RT_PRI) {
        return false;
    }
    if ((avail_idle & NUWA_CPU_GOLD_MASK) == 0ULL) {
        return false; /* No Gold fallback idle; avoid starvation. */
    }
    if (panel_dark) {
        return true;
    }
    const bool burst_active = touch_boost || gpu_lease || compute_burst;
    if (nuwa_prime_bg_blocked(eff_pri, bg_iso_en, burst_active)) {
        return true;
    }
    if (!burst_active && eff_pri < NUWA_SCHED_FG_PRI && role < 2u) {
        return true;
    }
    if (gpu_lease && role < 3u) {
        return true;
    }
    return false;
}

/* ---------- AST_QUANTUM Gold -> X3 Prime up-migration ---------- */

static inline bool nuwa_prime_should_upmigrate(uint32_t cur_cpu,
                                               uint32_t eff_pri,
                                               bool panel_dark,
                                               bool compute_burst,
                                               bool prime_idle,
                                               bool bg_iso_en)
{
    if (panel_dark || !compute_burst || !prime_idle) {
        return false;
    }
    if (cur_cpu < NUWA_CPU_GOLD_FIRST || cur_cpu > NUWA_CPU_GOLD_LAST) {
        return false;
    }
    if (nuwa_prime_bg_blocked(eff_pri, bg_iso_en, true)) {
        return false;
    }
    return eff_pri >= NUWA_SCHED_DEFAULT_PRI && eff_pri < NUWA_SCHED_KHOUSE_PRI;
}

/* ---------- Priority-tiered lsb_next idle CPU rotation ---------- */

static inline int nuwa_sched_lsb_next(uint64_t map, int last_chosen)
{
    if (map == 0ULL) {
        return -1;
    }
    if (last_chosen >= 0 && last_chosen < 63) {
        uint64_t above = map & (~0ULL << (uint32_t)(last_chosen + 1));
        if (above != 0ULL) {
            return __builtin_ctzll(above);
        }
    }
    return __builtin_ctzll(map);
}

static inline int nuwa_sched_pick_e_idle_cpu(uint64_t idle_map, int last_chosen)
{
    uint64_t e_map = idle_map & NUWA_CPU_E_MASK;
    if (e_map != 0ULL) {
        return nuwa_sched_lsb_next(e_map, last_chosen);
    }
    return nuwa_sched_lsb_next(idle_map, last_chosen);
}

/*
 * Returns chosen CPU ID in idle_map, or -1 if Prime 7 is the only idle core
 * and must be withheld (only when other_online != 0 so callers never deadlock).
 */
static inline int nuwa_sched_pick_p_idle_cpu(uint64_t idle_map,
                                             uint64_t other_online,
                                             uint32_t eff_pri,
                                             uint32_t role,
                                             int last_chosen,
                                             bool low_power,
                                             bool panel_dark,
                                             bool touch_boost,
                                             bool gpu_lease,
                                             bool compute_burst,
                                             bool bg_iso_en)
{
    if (idle_map == 0ULL) {
        return -1;
    }
    const bool prime_idle = (idle_map & NUWA_CPU_PRIME_BIT) != 0ULL;
    const bool prime_reserved = gpu_lease && role < 3u && other_online != 0ULL;
    if (prime_idle && !prime_reserved &&
        nuwa_prime_dual_gate_pick(eff_pri, role, panel_dark, touch_boost, gpu_lease,
                                  compute_burst, bg_iso_en, true)) {
        return (int)NUWA_CPU_PRIME;
    }

    const uint64_t gold_idle = idle_map & NUWA_CPU_GOLD_MASK;
    if (gold_idle != 0ULL) {
        const uint64_t a715_idle = gold_idle & NUWA_CPU_A715_MASK;
        const uint64_t a710_idle = gold_idle & NUWA_CPU_A710_MASK;
        const bool prefer_a715 = !low_power && (role >= 2u || eff_pri >= NUWA_SCHED_FG_PRI);
        if (prefer_a715) {
            if (a715_idle != 0ULL) {
                return nuwa_sched_lsb_next(a715_idle, last_chosen);
            }
            return nuwa_sched_lsb_next(a710_idle, last_chosen);
        } else {
            if (a710_idle != 0ULL) {
                return nuwa_sched_lsb_next(a710_idle, last_chosen);
            }
            return nuwa_sched_lsb_next(a715_idle, last_chosen);
        }
    }

    /* Only Prime 7 (or non-Gold) is idle. */
    if (prime_idle && other_online != 0ULL && eff_pri < NUWA_SCHED_RT_PRI) {
        const bool prime_reserved = gpu_lease && role < 3u;
        if (panel_dark || prime_reserved || nuwa_prime_bg_blocked(eff_pri, bg_iso_en, touch_boost || gpu_lease || compute_burst)) {
            return -1;
        }
    }
    return nuwa_sched_lsb_next(idle_map, last_chosen);
}

/* ---------- Work Interval interactive classification & frame tracking ---------- */

#define NUWA_WI_LOCK_MAX_SPINS 64u
struct nuwa_wi_frame_tracker {
    uint64_t last_ns[4];
    uint32_t run_len[4];
    volatile uint32_t lock[4]; /* Lightweight per-slot spinlock for SMP wi_notify (#63 P1-4) */
    uint32_t contention_drops[4]; /* P0-3: bounded spin drop telemetry */
};

/* Returns slot 0..3 for interactive WI types, or -1 if non-interactive. */
static inline int nuwa_wi_classify_interactive(uint32_t create_flags)
{
    switch (create_flags & NUWA_WI_TYPE_MASK) {
    case NUWA_WI_TYPE_CA_RENDER:    return 0;
    case NUWA_WI_TYPE_CA_CLIENT:    return 1;
    case NUWA_WI_TYPE_HID_DELIVERY: return 2;
    case NUWA_WI_TYPE_COMPOSITOR:   return 3;
    default:                        return -1;
    }
}

/*
 * Track consecutive interactive frame deliveries.
 * Returns true only when >= 2 consecutive frames arrive within [4 ms, 35 ms]
 * (so sparse ~10 Hz static home clock redraws never trigger boost).
 */
static inline bool nuwa_wi_frame_run_update(struct nuwa_wi_frame_tracker *tr,
                                            int slot,
                                            uint64_t now_ns)
{
    if (!tr || slot < 0 || slot >= 4 || now_ns == 0ULL) {
        return false;
    }
    uint32_t spins = 0u;
    while (__atomic_exchange_n(&tr->lock[slot], 1u, __ATOMIC_ACQUIRE) != 0u) {
        /* Scheduler callback context: bounded spin only, never sleep or hang. */
        if (++spins >= NUWA_WI_LOCK_MAX_SPINS) {
            __atomic_fetch_add(&tr->contention_drops[slot], 1u, __ATOMIC_RELAXED);
            return false;
        }
    }
    bool cont = false;
    const uint64_t prev = tr->last_ns[slot];
    if (prev == 0ULL || now_ns < prev) {
        tr->last_ns[slot] = now_ns;
        tr->run_len[slot] = 1u;
        cont = false;
    } else {
        const uint64_t delta = now_ns - prev;
        if (delta < NUWA_WI_MIN_FRAME_NS) {
            cont = tr->run_len[slot] >= 2u; /* dedup */
        } else {
            tr->last_ns[slot] = now_ns;
            if (delta <= NUWA_WI_MAX_FRAME_NS) {
                if (tr->run_len[slot] < NUWA_WI_RUN_CAP) {
                    tr->run_len[slot]++;
                }
                cont = tr->run_len[slot] >= 2u;
            } else {
                tr->run_len[slot] = 1u;
                cont = false;
            }
        }
    }
    __atomic_store_n(&tr->lock[slot], 0u, __ATOMIC_RELEASE);
    return cont;
}

/* Gate WI overrun boost: require either a continuous frame run (>= 2 frames within 50 ms)
 * or an active touch edge, so sparse 10 Hz static clock redraws on CA_RENDER/COMPOSITOR
 * never spuriously boost CPU/Prime clocks while 120 Hz scroll stays zero-latency. */
static inline bool nuwa_wi_should_boost_overrun(int slot,
                                                bool cont_run,
                                                bool overrun,
                                                bool touch_active)
{
    (void)slot;
    return overrun && (cont_run || touch_active);
}

static inline bool nuwa_wi_should_rush(int slot,
                                       bool cont_run,
                                       bool half_rush,
                                       bool touch_active)
{
    (void)slot;
    return half_rush && (cont_run || touch_active);
}

static inline bool nuwa_wi_is_budget_pct(uint64_t start_ns,
                                         uint64_t finish_ns,
                                         uint64_t deadline_ns,
                                         uint32_t pct)
{
    if (deadline_ns == 0ULL || deadline_ns <= start_ns || finish_ns <= start_ns) {
        return false;
    }
    if (finish_ns > deadline_ns) {
        return true;
    }
    const uint64_t budget = deadline_ns - start_ns;
    const uint64_t spent = finish_ns - start_ns;
    if (spent >= budget) {
        return true;
    }
    if (spent <= (UINT64_MAX / 100ULL) && pct > 0u && budget <= (UINT64_MAX / pct)) {
        return spent * 100ULL >= budget * pct;
    }
    return (spent / 100ULL) * 100ULL >= (budget / 100ULL) * pct;
}

static inline bool nuwa_wi_is_half_frame_rush(uint64_t start_ns,
                                              uint64_t finish_ns,
                                              uint64_t deadline_ns)
{
    return nuwa_wi_is_budget_pct(start_ns, finish_ns, deadline_ns, NUWA_WI_HALF_FRAME_PCT);
}

static inline bool nuwa_wi_is_overrun(uint64_t start_ns,
                                      uint64_t finish_ns,
                                      uint64_t deadline_ns)
{
    return nuwa_wi_is_budget_pct(start_ns, finish_ns, deadline_ns, NUWA_WI_OVERRUN_PCT);
}

/* ---------- Connectivity / sync thread group isolation ---------- */

static inline const char *nuwa_conn_tg_basename(const char *comm)
{
    if (!comm || comm[0] == '\0') {
        return "";
    }
    const char *slash = strrchr(comm, '/');
    return slash ? (slash + 1) : comm;
}

static inline bool nuwa_conn_tg_match_name(const char *comm)
{
    const char *name = nuwa_conn_tg_basename(comm);
    if (name[0] == '\0') {
        return false;
    }
    static const char *const kNames[] = {
        "airportd",
        "wifid",
        "bluetoothd",
        "sharingd",
        "wifip2pd",
        "mDNSResponder",
        "configd",
        "coreaudiod",
        /* Wave 8 Direction C: high-noise background daemons from live top-cpu */
        "trustd",
        "cloudd",
        "accountsd",
        "amsaccountsd",
        "amsengagementd",
        "analyticsd",
        "biomed",
        "contextstored",
        "dasd",
        "suggestd",
        "logd_helper",
        "CacheDelete",
        "PerfPowerService",
        "routined",
        "symptomsd",
        "fileproviderd",
        "accessoryupdater",
        "networkservicepr",
        "chronod",
        "homed",
        "mapssyncd",
        "destinationd",
        "calaccessd",
        "linkd",
        "remindd",
        "dataaccessd",
        "nsurlsessiond",
        "securityd",
    };
    for (size_t i = 0u; i < sizeof(kNames) / sizeof(kNames[0]); ++i) {
        if (strcmp(name, kNames[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* coreaudiod/wifid/bluetoothd get STRICT_TIMERS TG isolation but MUST NOT be steered E-only. */
static inline bool nuwa_conn_tg_should_steer_e(const char *comm)
{
    const char *name = nuwa_conn_tg_basename(comm);
    if (!nuwa_conn_tg_match_name(name)) {
        return false;
    }
    return strcmp(name, "coreaudiod") != 0 &&
           strcmp(name, "wifid") != 0 &&
           strcmp(name, "bluetoothd") != 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_SCHED_POLICY_H */

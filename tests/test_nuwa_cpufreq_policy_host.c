// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for NuwaCpuFreqPolicy.h:
// cluster utilization aggregation, 4-tick qexp sliding window with peak-load gate,
// and single-thread cold-start saturation retention.
#include <assert.h>
#include <stdio.h>
#include "NuwaCpuFreqPolicy.h"
#include "common/NuwaRpmhTcsPolicy.h"

static void test_cluster_util_pm(void) {
    const uint32_t migrated[8] = {100u, 50u, 20u, 450u, 400u, 0u, 0u, 900u};
    assert(nuwa_cpufreq_cluster_util_pm(migrated, 0u, 3u) == 170u);
    /* Two Gold cores at 450+400 aggregate to 850 (not 450 max) */
    assert(nuwa_cpufreq_cluster_util_pm(migrated, 3u, 4u) == 850u);
    assert(nuwa_cpufreq_cluster_util_pm(migrated, 7u, 1u) == 900u);

    /* Saturation clamps to 1000‰ */
    const uint32_t saturated[8] = {600u, 600u, 600u, 500u, 500u, 500u, 500u, 1000u};
    assert(nuwa_cpufreq_cluster_util_pm(saturated, 0u, 3u) == 1000u);
    assert(nuwa_cpufreq_cluster_util_pm(saturated, 3u, 4u) == 1000u);
    assert(nuwa_cpufreq_cluster_util_pm(saturated, 7u, 1u) == 1000u);
    assert(nuwa_cpufreq_cluster_util_pm(NULL, 0u, 3u) == 0u);
    assert(nuwa_cpufreq_cluster_util_pm(migrated, 0u, 0u) == 0u);
}

static void test_qexp_window(void) {
    struct nuwa_qexp_window w;
    nuwa_qexp_window_reset(&w);

    /* Bright static desktop idle: even 2 expiries must NOT false-trigger */
    assert(nuwa_qexp_window_step(&w, 1u, 1, 100u, 50u) == 0);
    assert(nuwa_qexp_window_step(&w, 1u, 1, 120u, 60u) == 0);

    /* Load spike while window still holds 2 expiries -> triggers! */
    assert(nuwa_qexp_window_step(&w, 0u, 1, 400u, 0u) == 1);

    /* After 4 zero ticks, expiries roll out of the window */
    assert(nuwa_qexp_window_step(&w, 0u, 1, 400u, 0u) == 1);
    assert(nuwa_qexp_window_step(&w, 0u, 1, 400u, 0u) == 0);

    /* Display off resets window and never triggers */
    assert(nuwa_qexp_window_step(&w, 5u, 0, 900u, 900u) == 0);
    assert(nuwa_qexp_window_step(&w, 0u, 1, 900u, 900u) == 0);
}

static void test_single_thread_busy(void) {
    assert(nuwa_cpufreq_single_thread_busy(700u, 0u) == 1);
    assert(nuwa_cpufreq_single_thread_busy(0u, 650u) == 1);
    assert(nuwa_cpufreq_single_thread_busy(699u, 649u) == 0);
    /* When single-threaded cold start keeps frame_idle_250ms == 0, down hold stays active (200 ms) */
    assert(nuwa_cpufreq_down_hold_ns(1, 0, 0, 0) == NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS);
    assert(nuwa_cpufreq_down_hold_ns(1, 0, 0, 1) == NUWA_CPUFREQ_IDLE_DOWN_HOLD_NS);
}

static void test_bug_fixes_62(void) {
    /* Bug 1: ACV=8 only at Tier >= 2 (Tier 1 stays 0). */
    assert(nuwa_cpufreq_acv_vote(0u) == 0u);
    assert(nuwa_cpufreq_acv_vote(1u) == 0u);
    assert(nuwa_cpufreq_acv_vote(2u) == 8u);

    /* Bug 2: post-touch cooldown floor 50% / 350 ms (bound to real touch end). */
    assert(NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT == 50u);
    assert(NUWA_CPUFREQ_COOLDOWN_NS == 350000000ULL);
    assert(nuwa_cpufreq_domain_floor_pct(2u, 0, 0, 1, 100000000ULL) == 50u);
    assert(nuwa_cpufreq_domain_floor_pct(2u, 0, 0, 1, 350000000ULL) == 0u);

    /* Bug 3: heavy_framing must NOT overwrite Prime (domain 2) to 100%. */
    assert(nuwa_cpufreq_domain_floor_pct(2u, 1, 0, 1, 500000000ULL) == 50u);
    assert(nuwa_cpufreq_domain_floor_pct(1u, 1, 0, 1, 500000000ULL) == 50u);
    /* Wave 4 (#62): gentle touch start 60% (~1681 MHz on d1); half-frame rush/overrun lifts to 75%. */
    assert(NUWA_CPUFREQ_TOUCH_FLOOR_PCT == 60u);
    assert(nuwa_cpufreq_domain_floor_pct(2u, 1, 1, 1, 0ULL) == 60u);
    assert(nuwa_cpufreq_domain_floor_pct_ex(1u, 0, 1, 0, 1, 0, 0ULL) == 60u);
    assert(nuwa_cpufreq_domain_floor_pct_ex(1u, 0, 1, 1, 1, 0, 0ULL) == 75u);
    assert(nuwa_cpufreq_domain_floor_pct_ex(2u, 1, 1, 1, 1, 1, 0ULL) == 0u);
    assert(nuwa_cpufreq_domain_floor_pct(0u, 1, 1, 1, 0ULL) == 0u);
    /* Wave 4 (#63 P1-3): only domain 0 enters d0 floor branch. */
    assert(nuwa_cpufreq_should_apply_d0_floor(0u) == 1);
    assert(nuwa_cpufreq_should_apply_d0_floor(1u) == 0);
    assert(nuwa_cpufreq_should_apply_d0_floor(2u) == 0);
    /* Wave 4 (#63): TCS reclaim safety after 200 ms timeout. */
    bool warn = false;
    assert(nuwa_mem_bcm_reclaim_decide(true, 1000000ULL, 0u, 0ULL, 1000ULL, &warn) == NUWA_TCS_RECLAIM_FINISH_OK);
    assert(nuwa_mem_bcm_reclaim_decide(false, 199999999ULL, 0u, 0ULL, 1000ULL, &warn) == NUWA_TCS_RECLAIM_WAIT);
    assert(nuwa_mem_bcm_reclaim_decide(false, 200000000ULL, 0u, 0ULL, 1000000000ULL, &warn) == NUWA_TCS_RECLAIM_STILL_BUSY_KEEP_LOCK);
    assert(warn == true);
    /* Warning rate-limited within 1 s. */
    assert(nuwa_mem_bcm_reclaim_decide(false, 250000000ULL, 0u, 1000000000ULL, 1500000000ULL, &warn) == NUWA_TCS_RECLAIM_STILL_BUSY_KEEP_LOCK);
    assert(warn == false);
    assert(nuwa_mem_bcm_reclaim_decide(false, 200000000ULL, 1u, 1000000000ULL, 2500000000ULL, &warn) == NUWA_TCS_RECLAIM_FINISH_TIMEOUT_IDLE);
    assert(warn == true);

    /* Bug 5: CPU ramp 1.50x / 700 pm. */
    assert(nuwa_cpufreq_ramp_need_khz(2000000u, 700u) == 0xffffffffu);
    assert(nuwa_cpufreq_ramp_need_khz(2000000u, 500u) == 1500000u);
    assert(nuwa_cpufreq_ramp_need_khz(1000000u, 600u) == 900000u);

    /* Bug 5: desktop HID d0 75% boost. */
    assert(nuwa_cpufreq_d0_hid_floor_pct(1, 1, 1, 0, 0u) == 75u);
    assert(nuwa_cpufreq_d0_hid_floor_pct(0, 1, 1, 0, 0u) == 0u);
    assert(nuwa_cpufreq_d0_hid_floor_pct(1, 1, 1, 1, 0u) == 0u);
    assert(nuwa_cpufreq_d0_hid_floor_pct(1, 1, 0, 0, 0u) == 0u);
    assert(nuwa_cpufreq_d0_hid_floor_pct(1, 1, 1, 0, 1u) == 0u);

    /* Bug 5: UFS cold-start boost (non-snowballing). */
    uint64_t until = 0ULL;
    const uint64_t t0 = 5000000000ULL;
    assert(nuwa_cpufreq_ufs_cold_boost_step(&until, t0, t0 - 1000000000ULL, 2u, 4096ULL, 1, 0u) == 0);
    assert(nuwa_cpufreq_ufs_cold_boost_step(&until, t0, t0 - 1000000000ULL, 4u, 4096ULL, 1, 0u) == 1);
    const uint64_t armed = until;
    assert(armed == t0 + NUWA_CPUFREQ_UFS_COLD_BOOST_NS);
    /* Subsequent ticks inside window do NOT snowball deadline. */
    assert(nuwa_cpufreq_ufs_cold_boost_step(&until, t0 + 200000000ULL, t0 - 1000000000ULL, 10u, 1048576ULL, 1, 0u) == 1);
    assert(until == armed);
    /* Display off or pressure >= 2 cancels immediately. */
    assert(nuwa_cpufreq_ufs_cold_boost_step(&until, t0 + 300000000ULL, t0 - 1000000000ULL, 10u, 1048576ULL, 1, 2u) == 0);
    assert(until == 0ULL);
    /* Unconditional 2 MiB burst triggers even without recent touch. */
    assert(nuwa_cpufreq_ufs_cold_boost_step(&until, t0 + 9000000000ULL, t0, 1u, 2097152ULL, 1, 0u) == 1);
}

int main(void) {
    test_cluster_util_pm();
    test_qexp_window();
    test_single_thread_busy();
    test_bug_fixes_62();
    printf("test_nuwa_cpufreq_policy_host: PASS\n");
    return 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for NuwaCpuFreqPolicy.h:
// cluster utilization aggregation, 4-tick qexp sliding window with peak-load gate,
// and single-thread cold-start saturation retention.
#include <assert.h>
#include <stdio.h>
#include "NuwaCpuFreqPolicy.h"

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

int main(void) {
    test_cluster_util_pm();
    test_qexp_window();
    test_single_thread_busy();
    printf("test_nuwa_cpufreq_policy_host: PASS\n");
    return 0;
}

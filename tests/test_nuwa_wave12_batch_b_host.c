// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "NuwaWave9Policy.h"
#include "NuwaCpuFreqPolicy.h"
#include "power/NuwaSchedPolicy.h"
#include "NuwaCpuGpuWaitPolicy.h"

static void test_wi_escalation_and_mask(void) {
    /* Separate per-severity throttles: Overrun MUST punch through Rush's 8 ms limit. */
    uint64_t last_rush = 0ULL, last_ovr = 0ULL;
    assert(nuwa_cpufreq_wi_rate_allow(100000000ULL, &last_rush, &last_ovr, 0) == 1);
    assert(nuwa_cpufreq_wi_rate_allow(102000000ULL, &last_rush, &last_ovr, 0) == 0); /* 2 ms < 8 ms rush throttled */
    assert(nuwa_cpufreq_wi_rate_allow(102000000ULL, &last_rush, &last_ovr, 1) == 1); /* Overrun punches through! */
    assert(nuwa_cpufreq_wi_rate_allow(104000000ULL, &last_rush, &last_ovr, 1) == 0); /* 2 ms < 4 ms overrun throttled */
    assert(nuwa_cpufreq_wi_rate_allow(106500000ULL, &last_rush, &last_ovr, 1) == 1); /* 4.5 ms >= 4 ms allowed */
    assert(nuwa_cpufreq_wi_rate_allow(108500000ULL, &last_rush, &last_ovr, 0) == 1); /* 8.5 ms >= 8 ms allowed */

    /* Atomic pending bitmask preserves concurrent Overrun regardless of Rush. */
    uint32_t mask = NUWA_CPUFREQ_WAKE_BIT_RUSH | NUWA_CPUFREQ_WAKE_BIT_OVERRUN;
    assert(nuwa_cpufreq_wi_highest_sev(mask) == NUWA_CPUFREQ_WAKE_WI_OVERRUN);
    assert(nuwa_cpufreq_wi_should_wake_mask(NUWA_CPUFREQ_WAKE_BIT_RUSH, NUWA_CPUFREQ_WAKE_WI_RUSH) == 0);
    assert(nuwa_cpufreq_wi_should_wake_mask(mask, NUWA_CPUFREQ_WAKE_WI_RUSH) == 1);
    assert(nuwa_cpufreq_wi_should_wake_mask(NUWA_CPUFREQ_WAKE_BIT_OVERRUN, NUWA_CPUFREQ_WAKE_WI_OVERRUN) == 1);
}

static void test_qexp_true_32ms_window(void) {
    struct nuwa_qexp_window w = {};
    /* At 16 ms cadence, two expiries 16 ms apart (<= 32 ms) MUST trigger. */
    assert(nuwa_qexp_window_step_ns(&w, 100000000ULL, 1u, 1, 400u, 0u) == 0);
    assert(nuwa_qexp_window_step_ns(&w, 116000000ULL, 1u, 1, 400u, 0u) == 1);

    /* Two expiries 40 ms apart (> 32 ms) MUST NOT trigger regardless of sample count. */
    nuwa_qexp_window_reset(&w);
    assert(nuwa_qexp_window_step_ns(&w, 100000000ULL, 1u, 1, 400u, 0u) == 0);
    assert(nuwa_qexp_window_step_ns(&w, 140000000ULL, 1u, 1, 400u, 0u) == 0);

    /* Display off resets window cleanly. */
    assert(nuwa_qexp_window_step_ns(&w, 145000000ULL, 1u, 0, 400u, 0u) == 0);
    assert(nuwa_qexp_window_step_ns(&w, 150000000ULL, 1u, 1, 400u, 0u) == 0);
}

static void test_wi_tracker_bounded_contention(void) {
    struct nuwa_wi_frame_tracker tr = {};
    /* Simulate lock held by another CPU: MUST return false safely & increment contention_drops[0]. */
    tr.lock[0] = 1u;
    assert(nuwa_wi_frame_run_update(&tr, 0, 100000000ULL) == false);
    assert(tr.contention_drops[0] == 1u);
    /* Release lock: normal tracking resumes. */
    tr.lock[0] = 0u;
    assert(nuwa_wi_frame_run_update(&tr, 0, 100000000ULL) == false);
    assert(nuwa_wi_frame_run_update(&tr, 0, 108260000ULL) == true);
}

static void test_ring_idle_and_disp_epoch(void) {
    /* Either IRQ increment OR ring already idle prevents blocking. */
    assert(nuwa_ring_idle_should_block_ex(10u, 10u, 0) == 1);
    assert(nuwa_ring_idle_should_block_ex(10u, 11u, 0) == 0);
    assert(nuwa_ring_idle_should_block_ex(10u, 10u, 1) == 0);

    /* Fresh post-wake dispOn=1 NEVER resets dark state even if gen changed from dark sleep. */
    assert(nuwa_gpu_disp_should_reset_dark(1, 3u, 4u) == 0);
    assert(nuwa_gpu_disp_should_reset_dark(0, 3u, 3u) == 1);
}

static void test_heavy_edge_deadline_anchor(void) {
    const uint64_t ev = 1000000000ULL;
    /* Consumed 20 ms late: deadline anchored to ev + 475 ms (NOT now + 475 ms). */
    assert(nuwa_heavy_edge_deadline_ns(ev, ev + 20000000ULL, 475000000ULL) == ev + 475000000ULL);
    /* Consumed after full 475 ms elapsed: returns 0 (already expired). */
    assert(nuwa_heavy_edge_deadline_ns(ev, ev + 500000000ULL, 475000000ULL) == 0ULL);
}

int main(void) {
    test_wi_escalation_and_mask();
    test_qexp_true_32ms_window();
    test_wi_tracker_bounded_contention();
    test_ring_idle_and_disp_epoch();
    test_heavy_edge_deadline_anchor();
    printf("test_nuwa_wave12_batch_b_host: PASS\n");
    return 0;
}

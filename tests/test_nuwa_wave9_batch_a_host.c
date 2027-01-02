/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaWave9Policy.h"

static void test_audio_idle_wait(void) {
    /* IOA2 present & fully idle -> 1000 ms watchdog (not 5 ms). */
    assert(nuwa_audio_serve_wait_ms(0, 0, 1, 0, 0ULL, 0) == 1000u);
    /* IOA2 active / running / capturing / pending frames / stop pending -> 5 ms. */
    assert(nuwa_audio_serve_wait_ms(1, 0, 1, 0, 0ULL, 0) == 5u);
    assert(nuwa_audio_serve_wait_ms(0, 1, 1, 0, 0ULL, 0) == 5u);
    assert(nuwa_audio_serve_wait_ms(0, 0, 1, 1, 0ULL, 0) == 5u);
    assert(nuwa_audio_serve_wait_ms(0, 0, 1, 0, 128ULL, 0) == 5u);
    assert(nuwa_audio_serve_wait_ms(0, 0, 1, 0, 0ULL, 1) == 5u);
    /* Legacy (non-IOA2): 100 ms active, 1000 ms idle. */
    assert(nuwa_audio_serve_wait_ms(1, 0, 0, 0, 0ULL, 0) == 100u);
    assert(nuwa_audio_serve_wait_ms(0, 0, 0, 0, 0ULL, 0) == 1000u);
}

static void test_wi_boost_wake(void) {
    /* No new WI seq -> do not wake. */
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 5u, NUWA_CPUFREQ_WAKE_NONE, NUWA_CPUFREQ_WAKE_WI_OVERRUN) == 0);
    /* Same or lower severity (not overrun) -> do not wake. */
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 6u, NUWA_CPUFREQ_WAKE_WI_RUSH, NUWA_CPUFREQ_WAKE_HID) == 0);
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 6u, NUWA_CPUFREQ_WAKE_WI_RUSH, NUWA_CPUFREQ_WAKE_WI_RUSH) == 0);
    /* Severity escalation -> wake. */
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 6u, NUWA_CPUFREQ_WAKE_HID, NUWA_CPUFREQ_WAKE_WI_RUSH) == 1);
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 6u, NUWA_CPUFREQ_WAKE_WI_RUSH, NUWA_CPUFREQ_WAKE_WI_OVERRUN) == 1);
    /* New overrun always wakes even if already in overrun. */
    assert(nuwa_cpufreq_gov_should_wake_boost(5u, 6u, NUWA_CPUFREQ_WAKE_WI_OVERRUN, NUWA_CPUFREQ_WAKE_WI_OVERRUN) == 1);
    /* Wraparound seq -> wake on escalation. */
    assert(nuwa_cpufreq_gov_should_wake_boost(UINT32_MAX, 0u, NUWA_CPUFREQ_WAKE_NONE, NUWA_CPUFREQ_WAKE_WI_RUSH) == 1);
}

static void test_gpu_time_window(void) {
    struct nuwa_gpu_time_window w;
    nuwa_gpu_win_reset(&w);
    uint64_t sb = 0, sn = 0, need = 0, peak = 0;
    int any = 0;

    /* High-frequency 4 ms samples over 200 ms: peak must stay held for full 256 ms. */
    uint64_t t = 1000000000ULL;
    nuwa_gpu_win_push(&w, t, 4000000ULL, 3600000ULL, 680u, 1, &sb, &sn, &need, &peak, &any);
    const uint64_t spike_peak = peak;
    assert(spike_peak > 600u);
    assert(any == 1);

    /* Push 20 idle 4 ms samples (80 ms elapsed): old count-based keep=16 would have evicted spike! */
    for (int i = 0; i < 20; ++i) {
        t += 4000000ULL;
        nuwa_gpu_win_push(&w, t, 4000000ULL, 0ULL, 220u, 0, &sb, &sn, &need, &peak, &any);
    }
    assert(peak == spike_peak);
    assert(any == 0); /* > 48 ms since active sample */

    /* Push past 48 ms integration tail + 256 ms peak hold (90 x 4 ms = 360 ms > 304 ms) -> peak expires. */
    for (int i = 0; i < 70; ++i) {
        t += 4000000ULL;
        nuwa_gpu_win_push(&w, t, 4000000ULL, 0ULL, 220u, 0, &sb, &sn, &need, &peak, &any);
    }
    assert(peak == 0ULL);

    /* Long sleep >= 100 ms resets history cleanly. */
    nuwa_gpu_win_reset(&w);
    nuwa_gpu_win_push(&w, t + 4000000ULL, 4000000ULL, 3600000ULL, 680u, 1, &sb, &sn, &need, &peak, &any);
    assert(peak > 600u);
    nuwa_gpu_win_push(&w, t + 200000000ULL, 200000000ULL, 0ULL, 220u, 0, &sb, &sn, &need, &peak, &any);
    assert(peak == 0ULL);
}

static void test_launch_boost_attribution(void) {
    struct nuwa_launch_boost_state st;
    nuwa_launch_boost_reset(&st);
    const uint64_t t0 = 5000000000ULL;

    /* Background bulk read (>= 4 MiB, no recent touch, no UI) -> DDR_ONLY, NOT Stage1/2! */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0, 0ULL, 0, 20ULL, 4194304ULL, 1, 0u) == NUWA_LAUNCH_DDR_ONLY);
    /* Expires after 400 ms. */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 400000000ULL, 0ULL, 0, 0ULL, 0ULL, 1, 0u) == NUWA_LAUNCH_NONE);

    /* Fixed 48 ms bucket accumulates reads across 8/16 ms ticks identically. */
    nuwa_launch_boost_reset(&st);
    assert(nuwa_cpufreq_launch_boost_step(&st, t0, t0 - 100000000ULL, 1, 4ULL, 100000ULL, 1, 0u) == NUWA_LAUNCH_NONE);
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 16000000ULL, t0 - 100000000ULL, 1, 4ULL, 100000ULL, 1, 0u) == NUWA_LAUNCH_STAGE1);
    assert(st.launch_until_ns == t0 + 16000000ULL + NUWA_LAUNCH_STAGE1_NS);

    /* Sustained reads upgrade Stage 1 -> Stage 2 (2000 ms total from launch_start, non-snowballing). */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 100000000ULL, t0 - 100000000ULL, 1, 20ULL, 1500000ULL, 1, 0u) == NUWA_LAUNCH_STAGE2);
    const uint64_t s2_end = st.launch_until_ns;
    assert(s2_end == t0 + 16000000ULL + NUWA_LAUNCH_STAGE2_NS);
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 500000000ULL, t0 - 100000000ULL, 1, 50ULL, 4000000ULL, 1, 0u) == NUWA_LAUNCH_STAGE2);
    assert(st.launch_until_ns == s2_end);

    /* Thermal pressure >= 2 or display off cancels immediately. */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 600000000ULL, t0 - 100000000ULL, 1, 0ULL, 0ULL, 1, 2u) == NUWA_LAUNCH_NONE);
}

int main(void) {
    test_audio_idle_wait();
    test_wi_boost_wake();
    test_gpu_time_window();
    test_launch_boost_attribution();
    printf("test_nuwa_wave9_batch_a_host: PASS\n");
    return 0;
}

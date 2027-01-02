// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "NuwaWave9Policy.h"
#include "NuwaGpuHurryPolicy.h"

static void test_gpu_window_cadence_invariance(void) {
    /* Replay a 50% busy workload over 48 ms at 2 ms, 4 ms, 8 ms, and 16 ms cadences. */
    const uint64_t step_list[4] = {2000000ULL, 4000000ULL, 8000000ULL, 16000000ULL};
    for (int c = 0; c < 4; ++c) {
        struct nuwa_gpu_time_window w = {};
        uint64_t dt = step_list[c];
        uint64_t now = 1000000000ULL;
        uint64_t sum_busy = 0, sum_ns = 0, need = 0, peak = 0;
        int any_active = 0;
        for (uint64_t t = 0; t < 48000000ULL; t += dt) {
            now += dt;
            nuwa_gpu_win_push(&w, now, dt, dt / 2ULL, 500u, 1,
                              &sum_busy, &sum_ns, &need, &peak, &any_active);
        }
        assert(sum_ns == 48000000ULL);
        assert(sum_busy == 24000000ULL);
        assert(need == 500u);
        assert(peak == 500u);
        assert(any_active == 1);

        /* At 2 ms cadence, push 120 idle samples (240 ms): 500 MHz peak MUST still be held! */
        uint64_t peak_after = 0;
        uint64_t hold_step = 2000000ULL;
        for (uint64_t t = 0; t < 240000000ULL; t += hold_step) {
            now += hold_step;
            nuwa_gpu_win_push(&w, now, hold_step, 0ULL, 220u, 0,
                              &sum_busy, &sum_ns, &need, &peak_after, &any_active);
        }
        assert(peak_after == 500u);

        /* Advance another 20 ms (total 260 ms > 256 ms): 500 MHz peak MUST have expired! */
        for (uint64_t t = 0; t < 20000000ULL; t += hold_step) {
            now += hold_step;
            nuwa_gpu_win_push(&w, now, hold_step, 0ULL, 220u, 0,
                              &sum_busy, &sum_ns, &need, &peak_after, &any_active);
        }
        assert(peak_after < 500u);

        /* Advance past the 48 ms decaying tail (total 310 ms > 304 ms): peak MUST reach 0! */
        for (uint64_t t = 0; t < 50000000ULL; t += hold_step) {
            now += hold_step;
            nuwa_gpu_win_push(&w, now, hold_step, 0ULL, 220u, 0,
                              &sum_busy, &sum_ns, &need, &peak_after, &any_active);
        }
        assert(peak_after == 0u);
    }
}

static void test_gpu_window_boundary_clip_and_counter_guard(void) {
    struct nuwa_gpu_time_window w = {};
    uint64_t sum_busy = 0, sum_ns = 0, need = 0, peak = 0;
    int any_active = 0;
    uint64_t now = 1000000000ULL;
    /* Sample 1: 40 ms full busy ending at t+40ms */
    now += 40000000ULL;
    nuwa_gpu_win_push(&w, now, 40000000ULL, 40000000ULL, 600u, 1,
                      &sum_busy, &sum_ns, &need, &peak, &any_active);
    /* Sample 2: 20 ms idle ending at t+60ms -> window [t+12ms, t+60ms] contains 28ms of Sample 1 + 20ms of Sample 2 */
    now += 20000000ULL;
    nuwa_gpu_win_push(&w, now, 20000000ULL, 0ULL, 220u, 0,
                      &sum_busy, &sum_ns, &need, &peak, &any_active);
    assert(sum_ns == 48000000ULL);
    assert(sum_busy == 28000000ULL);

    /* Counter guard: read error, backward wrap, anomalous spike, sleep gap */
    uint64_t bns = 999ULL;
    assert(nuwa_gpu_busy_delta_ns(100ULL, 200ULL, 0, 8000000ULL, &bns) == 1 && bns == 0ULL);
    assert(nuwa_gpu_busy_delta_ns(200ULL, 100ULL, 1, 8000000ULL, &bns) == 1 && bns == 0ULL);
    assert(nuwa_gpu_busy_delta_ns(0ULL, 1000000ULL, 1, 8000000ULL, &bns) == 1 && bns == 0ULL);
    assert(nuwa_gpu_busy_delta_ns(0ULL, 1000ULL, 1, 120000000ULL, &bns) == 1 && bns == 0ULL);
    /* Normal: 19200 ticks * 625 / 12 = 1,000,000 ns (1 ms) */
    assert(nuwa_gpu_busy_delta_ns(10000ULL, 29200ULL, 1, 8000000ULL, &bns) == 0);
    assert(bns == 1000000ULL);
}

static void test_hurry_per_frame_same_frame(void) {
    NuwaGpuHurryState st = {};
    uint64_t t = 1000000000ULL;
    uint64_t fid = 1ULL;

    /* Normal frames (8.26 ms, no fence wait) shift 0s cleanly */
    for (int i = 0; i < 5; ++i) {
        struct nuwa_gpu_hurry_frame f = {fid++, t, 0ull, t + 8260000ULL};
        t += 8260000ULL;
        assert(nuwa_gpu_hurry_observe_frame(&st, &f, 1) == 0);
    }
    assert(st.late_mask == 0u && st.observed == 5u);

    /* Missing fence evidence (fence_done_ns=0) on slow 16.5 ms frame MUST NOT hit */
    {
        struct nuwa_gpu_hurry_frame f = {fid++, t + 8260000ULL, 0ull, t + 16500000ULL};
        t += 16500000ULL;
        assert(nuwa_gpu_hurry_observe_frame(&st, &f, 1) == 0);
        assert(st.hits == 0u);
    }

    /* 3 frames missing vsync (16.5 ms) with same-frame fence completing 1 ms late -> trigger! */
    int triggered = 0;
    for (int i = 0; i < 3; ++i) {
        uint64_t vb = t + 8260000ULL;
        uint64_t fdone = vb + 1000000ULL;
        uint64_t ret = t + 16500000ULL;
        struct nuwa_gpu_hurry_frame f = {fid++, vb, fdone, ret};
        t = ret;
        triggered |= nuwa_gpu_hurry_observe_frame(&st, &f, 1);
    }
    assert(triggered == 1 && st.triggers == 1u);
    assert(nuwa_gpu_hurry_is_active_ex(&st, t + 1000000ULL, 0u, 1, 1) == 1);
    /* Idle immediately expires hold (protects IFPC gx-off >= 95%) */
    assert(nuwa_gpu_hurry_is_active_ex(&st, t + 1000000ULL, 0u, 1, 0) == 0);
    /* Thermal >= 2 disables hold */
    assert(nuwa_gpu_hurry_is_active_ex(&st, t + 1000000ULL, 2u, 1, 1) == 0);

    /* Sequence gap resets late_mask */
    {
        struct nuwa_gpu_hurry_frame gap = {fid + 5ULL, t + 8260000ULL, 0ull, t + 16500000ULL};
        assert(nuwa_gpu_hurry_observe_frame(&st, &gap, 1) == 0);
        assert(st.late_mask == 0u && st.gaps == 1u);
    }
}

int main(void) {
    test_gpu_window_cadence_invariance();
    test_gpu_window_boundary_clip_and_counter_guard();
    test_hurry_per_frame_same_frame();
    printf("test_nuwa_wave12_batch_a_host: PASS\n");
    return 0;
}

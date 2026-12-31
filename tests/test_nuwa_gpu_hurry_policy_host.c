/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "NuwaGpuHurryPolicy.h"

int main(void) {
    NuwaGpuHurryState st = {0};
    const uint64_t t0 = 1000000000ull;

    /* Normal 120 Hz frames (8.3 ms) never trigger */
    for (int i = 0; i < 40; ++i) {
        assert(nuwa_gpu_hurry_observe(&st, 8333333ull, 500000ull, t0 + (uint64_t)i * 8333333ull, 1) == 0);
    }
    assert(nuwa_gpu_hurry_is_active(&st, t0, 0u, 1) == 0);

    /* Missed frame with >= 2 ms late does not count */
    for (int i = 0; i < 5; ++i) {
        assert(nuwa_gpu_hurry_observe(&st, 16666666ull, 2500000ull, t0, 1) == 0);
    }
    assert(st.triggers == 0u);

    /* 2 missed frames < 2 ms late do not trigger yet */
    assert(nuwa_gpu_hurry_observe(&st, 16666666ull, 1200000ull, t0, 1) == 0);
    assert(nuwa_gpu_hurry_observe(&st, 16666666ull, 900000ull, t0 + 16000000ull, 1) == 0);
    assert(st.triggers == 0u);

    /* 3rd within 32-frame window triggers 5s hold */
    assert(nuwa_gpu_hurry_observe(&st, 16666666ull, 1500000ull, t0 + 32000000ull, 1) == 1);
    assert(st.triggers == 1u);
    assert(nuwa_gpu_hurry_is_active(&st, t0 + 1000000000ull, 0u, 1) == 1);
    assert(nuwa_gpu_hurry_is_active(&st, t0 + 1000000000ull, 1u, 1) == 1);
    assert(nuwa_gpu_hurry_is_active(&st, t0 + 1000000000ull, 2u, 1) == 0);
    assert(nuwa_gpu_hurry_is_active(&st, t0 + 5032000001ull, 0u, 1) == 0);
    assert(nuwa_gpu_hurry_is_active(&st, t0 + 1000000000ull, 0u, 0) == 0);

    /* Window slides out after 32 clean frames */
    NuwaGpuHurryState st2 = {0};
    nuwa_gpu_hurry_observe(&st2, 16666666ull, 1000000ull, t0, 1);
    nuwa_gpu_hurry_observe(&st2, 16666666ull, 1000000ull, t0, 1);
    for (int i = 0; i < 32; ++i) {
        nuwa_gpu_hurry_observe(&st2, 8333333ull, 0ull, t0, 1);
    }
    assert(nuwa_gpu_hurry_observe(&st2, 16666666ull, 1000000ull, t0, 1) == 0);
    assert(st2.triggers == 0u);

    printf("test_nuwa_gpu_hurry_policy_host: PASS\n");
    return 0;
}

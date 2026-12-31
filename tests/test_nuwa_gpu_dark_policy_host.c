/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "NuwaGpuDarkPolicy.h"

int main(void) {
    /* Default (allow_zero_bw=0): NEVER drop CN0/DDR votes to 0. */
    assert(nuwa_gpu_dark_should_zero_bw(0, 0, 1, 0u, 0u, 1u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(0, 0, 1, 0u, 0u, 1u, 20u) == 0);

    /* Explicit opt-in still rejects display-on, non-IFPC, busy, or active submit/preempt. */
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 0u, 0u, 1u, 0u) == 1);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 0u, 0u, 1u, 20u) == 1);
    assert(nuwa_gpu_dark_should_zero_bw(1, 1, 1, 0u, 0u, 1u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 0, 0u, 0u, 1u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 1u, 0u, 1u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 0u, 1u, 1u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 0u, 0u, 2u, 0u) == 0);
    assert(nuwa_gpu_dark_should_zero_bw(1, 0, 1, 0u, 0u, 1u, 21u) == 0);

    printf("TEST_NUWA_GPU_DARK_POLICY PASS\n");
    return 0;
}

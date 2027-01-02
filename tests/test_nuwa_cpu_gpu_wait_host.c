/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaCpuGpuWaitPolicy.h"

int main(void) {
    /* 1. Stepped HFI / OOB backoff: fine-grained start, monotone non-decreasing, >= 100 ms budget. */
    assert(nuwa_hfi_backoff_us(0u) == 5u);
    assert(nuwa_hfi_backoff_us(9u) == 5u);
    assert(nuwa_hfi_backoff_us(10u) == 20u);
    assert(nuwa_hfi_backoff_us(24u) == 20u);
    assert(nuwa_hfi_backoff_us(25u) == 50u);
    assert(nuwa_hfi_backoff_us(59u) == 50u);
    assert(nuwa_hfi_backoff_us(60u) == 100u);
    assert(nuwa_hfi_backoff_us(1000u) == 100u);

    uint32_t total_oob = 0u;
    uint32_t prev = 0u;
    for (uint32_t i = 0u; i < 150u; ++i) {
        const uint32_t d = nuwa_hfi_backoff_us(i);
        assert(d >= prev);
        prev = d;
        total_oob += d;
    }
    assert(total_oob > 10000u); /* > 10 ms for gmuSetOobGpuSet() */

    uint32_t total_hfi = 0u;
    for (uint32_t i = 0u; i < 1200u; ++i) {
        total_hfi += nuwa_hfi_backoff_us(i);
    }
    assert(total_hfi >= 100000u); /* >= 100 ms for AdrenoHfiExchange() */

    /* 2. ringIdle() lost-wakeup guard (including uint32_t wraparound). */
    assert(nuwa_ring_idle_should_block(0u, 0u) == 1);
    assert(nuwa_ring_idle_should_block(42u, 42u) == 1);
    assert(nuwa_ring_idle_should_block(42u, 43u) == 0);
    assert(nuwa_ring_idle_should_block(UINT32_MAX, 0u) == 0);
    assert(nuwa_ring_idle_should_block(UINT32_MAX, UINT32_MAX) == 1);

    /* 3. memBcm async-first fast probe + govThread sleep cap. */
    assert(NUWA_MEM_BCM_FAST_PROBE_SPINS * NUWA_MEM_BCM_FAST_PROBE_STEP_US <= 50u);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(0, 3000u) == 3000u);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(0, 16u) == 16u);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(1, 3000u) == NUWA_MEM_BCM_INFLIGHT_SLEEP_MS);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(1, 40u) == NUWA_MEM_BCM_INFLIGHT_SLEEP_MS);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(1, 16u) == NUWA_MEM_BCM_INFLIGHT_SLEEP_MS);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(1, 2u) == 2u);

    printf("test_nuwa_cpu_gpu_wait_host: PASS (oob=%uus hfi=%uus)\n", total_oob, total_hfi);
    return 0;
}

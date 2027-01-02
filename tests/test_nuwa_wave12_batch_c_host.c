// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "NuwaCpuGpuWaitPolicy.h"
#include "nuwa-ufs/NuwaUfsAsyncCore.h"
#include "NuwaWave9Policy.h"

static void test_tcs_and_oob_owner(void) {
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(1, 16u) == 2u);
    assert(nuwa_mem_bcm_gov_sleep_cap_ms(0, 16u) == 16u);

    /* Per-transaction HFI backoff context is isolated across calls. */
    struct nuwa_hfi_backoff_ctx a = {0u}, b = {0u};
    assert(nuwa_hfi_backoff_next_us(&a) == 5u);
    for (int i = 0; i < 15; ++i) (void)nuwa_hfi_backoff_next_us(&a);
    assert(nuwa_hfi_backoff_next_us(&a) == 20u);
    assert(nuwa_hfi_backoff_next_us(&b) == 5u);

    /* Single-owner IFPC OOB refcount reuses active OOB instead of re-polling HW. */
    struct nuwa_ifpc_oob_owner o = {};
    assert(nuwa_ifpc_oob_acquire_need_hw(&o) == 1);
    o.hw_held = 1u;
    assert(nuwa_ifpc_oob_acquire_need_hw(&o) == 0);
    assert(o.reused == 1u && o.refs == 2u);
    assert(nuwa_ifpc_oob_release_need_hw(&o) == 0);
    assert(o.refs == 1u && o.hw_held == 1u);
    assert(nuwa_ifpc_oob_release_need_hw(&o) == 1);
    assert(o.refs == 0u && o.hw_held == 0u);
}

static void test_ufs_atomic_active_and_ocs_deadline(void) {
    struct nuwa_ufs_pool pool = {};
    /* First bit 0 -> non-zero MUST return 0 (triggers watchdog wakeup). */
    assert(nuwa_ufs_pool_mark_async_active_mask(&pool, 0x1u) == 0u);
    /* Second concurrent bit non-zero -> non-zero returns non-zero (no redundant wake). */
    assert(nuwa_ufs_pool_mark_async_active_mask(&pool, 0x2u) == 0x1u);
    /* Clear mask and test single-slot mark. */
    pool.active_async_mask = 0u;
    assert(nuwa_ufs_pool_mark_async_active(&pool, 3) == 0u);
    assert(nuwa_ufs_pool_mark_async_active(&pool, 4) == (1u << 3));

    /* OCS elapsed deadline: 500 us budget. */
    assert(nuwa_ufs_ocs_elapsed_expired(0ULL, 1000ULL, NUWA_UFS_OCS_BUDGET_US) == 0);
    assert(nuwa_ufs_ocs_elapsed_expired(1000ULL, 1499ULL, NUWA_UFS_OCS_BUDGET_US) == 0);
    assert(nuwa_ufs_ocs_elapsed_expired(1000ULL, 1500ULL, NUWA_UFS_OCS_BUDGET_US) == 1);
}

static void test_launch_rolling_48ms_and_fg_attr(void) {
    struct nuwa_launch_boost_state st;
    nuwa_launch_boost_reset(&st);
    const uint64_t t0 = 5000000000ULL;

    /* Background bulk read on static screen-on (touch 2 s ago, ui_active=0) -> DDR_ONLY, NOT Stage 1! */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 2000000000ULL, t0, 0,
                                          20ULL, 5u * 1024u * 1024u, 1, 0u) == NUWA_LAUNCH_DDR_ONLY);

    /* Rolling 48 ms window accumulates across 30 ms boundary when direct touch edge occurred. */
    nuwa_launch_boost_reset(&st);
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 100000000ULL, t0 + 50000000ULL, 0,
                                          4ULL, 512u * 1024u, 1, 0u) == NUWA_LAUNCH_NONE);
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 130000000ULL, t0 + 50000000ULL, 0,
                                          4ULL, 512u * 1024u, 1, 0u) == NUWA_LAUNCH_STAGE1);
    /* Confirm Stage 2 (2000 ms total). */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 180000000ULL, t0 + 50000000ULL, 1,
                                          20ULL, 2u * 1024u * 1024u, 1, 0u) == NUWA_LAUNCH_STAGE2);
    /* Thermal pressure >= 2 disables immediately. */
    assert(nuwa_cpufreq_launch_boost_step(&st, t0 + 200000000ULL, t0 + 50000000ULL, 1,
                                          0ULL, 0ULL, 1, 2u) == NUWA_LAUNCH_NONE);
}

int main(void) {
    test_tcs_and_oob_owner();
    test_ufs_atomic_active_and_ocs_deadline();
    test_launch_rolling_48ms_and_fg_attr();
    printf("test_nuwa_wave12_batch_c_host: PASS\n");
    return 0;
}

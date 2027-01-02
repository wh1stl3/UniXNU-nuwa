/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "NuwaWave10Policy.h"

int main(void) {
    /* 1. Per-CPU cache-line aligned scheduler diag counters. */
    assert(sizeof(struct nuwa_sched_diag_line) == 64u);
    struct nuwa_sched_diag_line lines[NUWA_SCHED_DIAG_CPUS];
    memset(lines, 0, sizeof(lines));
    nuwa_sched_diag_pcpu_inc(lines, 0u, 0u);
    nuwa_sched_diag_pcpu_inc(lines, 7u, 0u);
    nuwa_sched_diag_pcpu_inc(lines, 3u, 2u);
    nuwa_sched_diag_pcpu_inc(lines, 99u, 0u); /* out-of-range ignored */
    nuwa_sched_diag_pcpu_inc(lines, 0u, 99u); /* out-of-range ignored */
    assert(nuwa_sched_diag_pcpu_sum(lines, 0u) == 2u);
    assert(nuwa_sched_diag_pcpu_sum(lines, 2u) == 1u);
    assert(nuwa_sched_diag_pcpu_sum(lines, 5u) == 0u);

    /* 2. UFS idle watchdog & OCS slow-slot defer/yield. */
    assert(nuwa_ufs_wd_should_sleep_idle(0u) == 1);
    assert(nuwa_ufs_wd_should_sleep_idle(1u) == 0);
    assert(nuwa_ufs_wd_should_sleep_idle(0x80000000u) == 0);
    assert(nuwa_ufs_ocs_probe_action(0u, 0u, 32u) == NUWA_UFS_OCS_READY);
    assert(nuwa_ufs_ocs_probe_action(0x0fu, 0u, 32u) == NUWA_UFS_OCS_DEFER);
    assert(nuwa_ufs_ocs_probe_action(0x0fu, 31u, 32u) == NUWA_UFS_OCS_DEFER);
    assert(nuwa_ufs_ocs_probe_action(0x0fu, 32u, 32u) == NUWA_UFS_OCS_TIMEOUT);

    /* 3. Metal cache VFS negative-path fast-reject. */
    assert(nuwa_vfs_metal_cache_candidate_name("anything", 1, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("Caches", 0, "air-v3", 6) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("abc123.air", 0, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("shader.nmpso", 0, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("index.idx", 0, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("cache.mtlb", 0, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("ff", 0, NULL, 0) == 1);
    assert(nuwa_vfs_metal_cache_candidate_name("libsystem.dylib", 0, NULL, 0) == 0);
    assert(nuwa_vfs_metal_cache_candidate_name("Info.plist", 0, NULL, 0) == 0);
    assert(nuwa_vfs_metal_cache_candidate_name("Assets.car", 0, NULL, 0) == 0);
    assert(nuwa_vfs_metal_cache_candidate_name("icon.png", 0, NULL, 0) == 0);
    assert(nuwa_vfs_metal_cache_candidate_name("Store.sqlite", 0, NULL, 0) == 0);

    printf("test_nuwa_wave10_batch_b_host: PASS\n");
    return 0;
}

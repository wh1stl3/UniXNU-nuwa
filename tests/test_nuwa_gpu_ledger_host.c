/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaGpuLedgerPolicy.h (#32). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../package/common/NuwaGpuLedgerPolicy.h"

int main(void) {
    /* 1. Page size conversion (4 KiB and 16 KiB) */
    assert(nuwa_gpu_pages_to_mb(256ULL, 12u) == 1ULL);
    assert(nuwa_gpu_pages_to_mb(262144ULL, 12u) == 1024ULL);
    assert(nuwa_gpu_pages_to_mb(64ULL, 14u) == 1ULL);
    assert(nuwa_gpu_pages_to_mb(65536ULL, 14u) == 1024ULL);
    assert(nuwa_gpu_pages_to_mb(1ULL, 22u) == 4ULL);
    assert(nuwa_gpu_pages_to_mb(UINT64_MAX, 22u) == UINT64_MAX);

    /* 2. Byte ceiling conversion + overflow */
    assert(nuwa_gpu_bytes_to_mb_ceil(0ULL) == 0ULL);
    assert(nuwa_gpu_bytes_to_mb_ceil(1ULL) == 1ULL);
    assert(nuwa_gpu_bytes_to_mb_ceil(1ULL << 20) == 1ULL);
    assert(nuwa_gpu_bytes_to_mb_ceil((1ULL << 20) + 1ULL) == 2ULL);
    assert(nuwa_gpu_bytes_to_mb_ceil(UINT64_MAX) > (1ULL << 43));

    /* 3. Ledger params */
    int tag = -1;
    uint32_t flags = 0u;
    assert(!nuwa_gpu_ledger_params(0u, &tag, &flags));
    assert(nuwa_gpu_ledger_params(1u, &tag, &flags));
    assert(tag == NUWA_GPU_LEDGER_TAG_GRAPHICS);
    assert(flags == NUWA_GPU_LEDGER_FLAG_FROM_KERN);
    assert(nuwa_gpu_ledger_params(1u, NULL, NULL));

    /* 4. Wired headroom guard (12 GiB SKU) */
    const uint64_t total_12g = 10170ULL;
    assert(nuwa_gpu_wired_headroom_allow(0u, false, 100ULL, 9999ULL, total_12g, 64ULL << 20));
    assert(nuwa_gpu_wired_headroom_allow(1u, true, 100ULL, 9999ULL, total_12g, 64ULL << 20));
    assert(nuwa_gpu_wired_headroom_allow(1u, false, 1024ULL, 2000ULL, total_12g, 32ULL << 20));
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 511ULL, 2000ULL, total_12g, 1ULL << 20));
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 512ULL, 2000ULL, total_12g, 65ULL << 20));
    /* 68% wired cap on 10170 MB = 6915 MB */
    assert(nuwa_gpu_wired_headroom_allow(1u, false, 2048ULL, 6900ULL, total_12g, 15ULL << 20));
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 2048ULL, 6900ULL, total_12g, 16ULL << 20));
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 2048ULL, UINT64_MAX - 1ULL, total_12g, 4ULL << 20));

    /* 5. Wired headroom guard (8 GiB SKU) */
    const uint64_t total_8g = 6400ULL;
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 447ULL, 1000ULL, total_8g, 1ULL << 20));
    assert(nuwa_gpu_wired_headroom_allow(1u, false, 448ULL, 1000ULL, total_8g, 64ULL << 20));
    assert(!nuwa_gpu_wired_headroom_allow(1u, false, 448ULL, 1000ULL, total_8g, 65ULL << 20));

    /* 6. 20,000-step deterministic 4K/12G pressure simulation */
    uint64_t avail = 6000ULL, wired = 1500ULL;
    uint32_t allowed = 0u, denied = 0u;
    for (uint32_t step = 0u; step < 20000u; ++step) {
        const uint64_t req = 32ULL << 20;
        if (nuwa_gpu_wired_headroom_allow(1u, false, avail, wired, total_12g, req)) {
            avail -= 32ULL;
            wired += 32ULL;
            assert(avail >= NUWA_GPU_POST_FLOOR_MB_12G);
            ++allowed;
        } else {
            ++denied;
            /* Simulate client cache flush releasing 128 MB */
            if (wired > 1500ULL + 128ULL) {
                wired -= 128ULL;
                avail += 128ULL;
            }
        }
        /* Compositor must always pass */
        assert(nuwa_gpu_wired_headroom_allow(1u, true, avail, wired, total_12g, req));
    }
    assert(allowed > 0u && denied > 0u);

    /* 7. Protected core daemon names */
    assert(nuwa_jetsam_is_protected_name("amfid"));
    assert(nuwa_jetsam_is_protected_name("backboardd"));
    assert(nuwa_jetsam_is_protected_name("SpringBoard"));
    assert(nuwa_jetsam_is_protected_name("launchservicesd"));
    assert(!nuwa_jetsam_is_protected_name("com.example.game"));
    assert(!nuwa_jetsam_is_protected_name(""));
    assert(!nuwa_jetsam_is_protected_name(NULL));

    /* 8. Non-blocking GPU jetsam reclaim rate-limit & threshold gate */
    assert(!nuwa_gpu_reclaim_should_trigger(0u, 1000ULL, 0ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 512ULL, NUWA_GPU_RECLAIM_AVAIL_THRESH_MB));
    assert(nuwa_gpu_reclaim_should_trigger(1u, 1000ULL, 0ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 512ULL, NUWA_GPU_RECLAIM_AVAIL_THRESH_MB));
    assert(!nuwa_gpu_reclaim_should_trigger(1u, 1100ULL, 1000ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 512ULL, NUWA_GPU_RECLAIM_AVAIL_THRESH_MB));
    assert(nuwa_gpu_reclaim_should_trigger(1u, 1200ULL, 1000ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 512ULL, NUWA_GPU_RECLAIM_AVAIL_THRESH_MB));
    assert(!nuwa_gpu_reclaim_should_trigger(1u, 2000ULL, 1000ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 1500ULL, NUWA_GPU_RECLAIM_AVAIL_THRESH_MB));
    assert(nuwa_gpu_reclaim_should_trigger(1u, 2000ULL, 1000ULL, NUWA_GPU_RECLAIM_MIN_INTERVAL_MS, 1024ULL, 0ULL));

    puts("TEST_NUWA_GPU_LEDGER PASS");
    return 0;
}

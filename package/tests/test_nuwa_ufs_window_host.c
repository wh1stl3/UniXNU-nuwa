/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaUfsWindow.h"

int main(void) {
    /* 1. Read vs Write slot fairness caps */
    assert(nuwa_ufs_effective_cap(31u, 0) == 31u);
    assert(nuwa_ufs_effective_cap(31u, 1) == 16u);
    assert(nuwa_ufs_effective_cap(31u, 0) - nuwa_ufs_effective_cap(31u, 1) == 15u);
    assert(nuwa_ufs_effective_cap(16u, 1) == 8u);
    assert(nuwa_ufs_effective_cap(1u, 1) == 1u);
    assert(nuwa_ufs_effective_cap(0u, 0) == 1u);

    /* 2. Dynamic chunk sizing */
    assert(nuwa_ufs_chunk_blocks(0u, 31u) == 0u);
    assert(nuwa_ufs_chunk_blocks(12u, 31u) == 12u);
    assert(nuwa_ufs_chunk_blocks(64u, 31u) == 16u);
    assert(nuwa_ufs_chunk_blocks(256u, 31u) == 32u);
    assert(nuwa_ufs_chunk_blocks(1024u, 31u) == 64u);
    assert(nuwa_ufs_chunk_blocks(4096u, 31u) == 128u);

    /* 3. DMA segment boundary & alignment guards */
    const uint64_t limit = (1ULL << 36);
    assert(nuwa_ufs_dma_seg_ok(0x80000000ULL, 4096ULL, limit) == 1);
    assert(nuwa_ufs_dma_seg_ok(0ULL, 4096ULL, limit) == 0);
    assert(nuwa_ufs_dma_seg_ok(0x80000001ULL, 4096ULL, limit) == 0);
    assert(nuwa_ufs_dma_seg_ok(0x80000000ULL, 2048ULL, limit) == 0);
    assert(nuwa_ufs_dma_seg_ok(limit - 4096ULL, 4096ULL, limit) == 1);
    assert(nuwa_ufs_dma_seg_ok(limit - 4096ULL, 8192ULL, limit) == 0);
    assert(nuwa_ufs_dma_seg_ok(limit, 4096ULL, limit) == 0);

    /* 4. Write window fence (overflow-safe) */
    assert(nuwa_ufs_lba_in_window(1000ULL, 10u, 1000ULL, 100ULL) == 1);
    assert(nuwa_ufs_lba_in_window(1090ULL, 10u, 1000ULL, 100ULL) == 1);
    assert(nuwa_ufs_lba_in_window(1090ULL, 11u, 1000ULL, 100ULL) == 0);
    assert(nuwa_ufs_lba_in_window(999ULL, 1u, 1000ULL, 100ULL) == 0);
    assert(nuwa_ufs_lba_in_window(1000ULL, 0u, 1000ULL, 100ULL) == 0);
    assert(nuwa_ufs_lba_in_window(UINT64_MAX, 1u, 0ULL, UINT64_MAX) == 0);

    /* 5. SCSI BUSY / TASK SET FULL retry */
    assert(nuwa_ufs_scsi_retryable(0x08u, 0u) == 1);
    assert(nuwa_ufs_scsi_retryable(0x28u, 3u) == 1);
    assert(nuwa_ufs_scsi_retryable(0x28u, 4u) == 0);
    assert(nuwa_ufs_scsi_retryable(0x02u, 0u) == 0);

    /* 6. ABBA deadlock & Region A/B slot.bit doorbell */
    assert(nuwa_ufs_may_block_for_slot(0u) == 1);
    assert(nuwa_ufs_may_block_for_slot(1u) == 0);
    assert(nuwa_ufs_doorbell_done(0x00000000u, (1u << 14)) == 1);
    assert(nuwa_ufs_doorbell_done(0x00004000u, (1u << 14)) == 0);
    assert(nuwa_ufs_doorbell_done(0x00000000u, 0u) == 0);

    /* 7. Simulated 31-slot ring sliding window drain + poison stop */
    const uint32_t total_blocks = 4096u;
    uint32_t sent = 0u, done = 0u, in_flight = 0u, peak = 0u;
    const uint32_t cap = nuwa_ufs_effective_cap(31u, 0);
    uint32_t q[NUWA_UFS_HW_SLOTS];
    uint32_t head = 0u, tail = 0u;
    while (done < total_blocks) {
        while (sent < total_blocks && in_flight < cap) {
            if (!nuwa_ufs_may_block_for_slot(in_flight) && in_flight >= 24u) break;
            const uint32_t chunk = nuwa_ufs_chunk_blocks(total_blocks - sent, cap);
            q[tail++ % NUWA_UFS_HW_SLOTS] = chunk;
            sent += chunk;
            in_flight++;
            if (in_flight > peak) peak = in_flight;
        }
        assert(in_flight > 0u);
        const uint32_t fin = q[head++ % NUWA_UFS_HW_SLOTS];
        done += fin;
        in_flight--;
    }
    assert(done == total_blocks && in_flight == 0u && peak >= 16u);
    printf("TEST_NUWA_UFS_WINDOW PASS (peak=%u/%u)\n", peak, cap);
    return 0;
}

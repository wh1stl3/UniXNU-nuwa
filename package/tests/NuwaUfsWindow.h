/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C/C++ UFS 4.0 31-slot sliding-window scheduler, write fairness cap,
 * DMA boundary guard, and retry/poison state machine for nuwa (SM8550).
 * Combines Kerfand-UniXNU-fuxi zero-copy PRDT concepts with nx789j-hakios-ios26
 * Wave-64/65 sliding window & read-fairness write slot cap.
 * Shared between ShengUfs patches and host unit tests. */
#ifndef NUWA_UFS_WINDOW_H
#define NUWA_UFS_WINDOW_H

#include <stdint.h>

#define NUWA_UFS_HW_SLOTS          32u
#define NUWA_UFS_POOL_SLOTS_MAX    31u  /* 1 slot reserved for panic/emergency */
#define NUWA_UFS_WRITE_CAP_MAX     16u  /* never starve UI/APFS reads */
#define NUWA_UFS_PRD_MAX_BYTES     262144u /* 256 KiB per PRDT entry */
#define NUWA_UFS_PAGE_BYTES        4096u
#define NUWA_UFS_MAX_PRDS_4K_UCD   192u /* (4096 - 1024) / 16 */
#define NUWA_UFS_BUSY_RETRIES_MAX  4u

/* Effective max in-flight slots for a single request. */
static inline uint32_t nuwa_ufs_effective_cap(uint32_t pool_slots, int is_write) {
    if (pool_slots == 0u) return 1u;
    if (pool_slots > NUWA_UFS_POOL_SLOTS_MAX) pool_slots = NUWA_UFS_POOL_SLOTS_MAX;
    if (is_write) {
        uint32_t wcap = pool_slots / 2u + (pool_slots & 1u);
        if (wcap > NUWA_UFS_WRITE_CAP_MAX) wcap = NUWA_UFS_WRITE_CAP_MAX;
        if (wcap < 1u) wcap = 1u;
        return wcap;
    }
    return pool_slots;
}

/* Dynamic chunk size (in 4 KiB blocks) tuned to saturate 16-31 slots without excessive fragmentation. */
static inline uint32_t nuwa_ufs_chunk_blocks(uint32_t remaining_blocks, uint32_t cap_slots) {
    if (remaining_blocks == 0u) return 0u;
    uint32_t chunk = 128u; /* 512 KiB */
    if (remaining_blocks < 32u) chunk = remaining_blocks;
    else if (remaining_blocks < 128u) chunk = 16u;       /* 64 KiB */
    else if (remaining_blocks < 512u) chunk = 32u;       /* 128 KiB */
    else if (cap_slots >= 16u && remaining_blocks < 2048u) chunk = 64u; /* 256 KiB */
    if (chunk > remaining_blocks) chunk = remaining_blocks;
    return chunk;
}

/* Strict DMA physical range check (SM8550 Stage-1 36-bit SMMU boundary + 4 KiB alignment). */
static inline int nuwa_ufs_dma_seg_ok(uint64_t phys, uint64_t len, uint64_t dma_limit) {
    if (phys == 0ULL || len == 0ULL) return 0;
    if ((phys & (NUWA_UFS_PAGE_BYTES - 1ULL)) != 0ULL) return 0;
    if ((len & (NUWA_UFS_PAGE_BYTES - 1ULL)) != 0ULL) return 0;
    if (phys >= dma_limit) return 0;
    if (len > dma_limit - phys) return 0;
    return 1;
}

/* Write window fence check (overflow-safe). */
static inline int nuwa_ufs_lba_in_window(
    uint64_t base_lba,
    uint32_t blocks,
    uint64_t win_first,
    uint64_t win_blocks)
{
    if (blocks == 0u || win_blocks == 0u) return 0;
    if (base_lba < win_first) return 0;
    const uint64_t rel = base_lba - win_first;
    if (rel >= win_blocks) return 0;
    if ((uint64_t)blocks > win_blocks - rel) return 0;
    return 1;
}

/* Decide whether a SCSI status code warrants backoff retry under deep queue depth. */
static inline int nuwa_ufs_scsi_retryable(uint8_t scsi_status, uint32_t attempt) {
    if (attempt >= NUWA_UFS_BUSY_RETRIES_MAX) return 0;
    /* BUSY (0x08) or TASK SET FULL (0x28) */
    return (scsi_status == 0x08u || scsi_status == 0x28u) ? 1 : 0;
}

/* ABBA deadlock rule: only block on slot acquire when this request holds 0 slots in flight. */
static inline int nuwa_ufs_may_block_for_slot(uint32_t in_flight) {
    return (in_flight == 0u) ? 1 : 0;
}

/* Completion doorbell check using slot.bit (works for both Region A even entries and Region B). */
static inline int nuwa_ufs_doorbell_done(uint32_t utrldbr, uint32_t slot_bit) {
    return (slot_bit != 0u && (utrldbr & slot_bit) == 0u) ? 1 : 0;
}

#endif /* NUWA_UFS_WINDOW_H */

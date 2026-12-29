/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C UFS microbenchmark core (#33):
 *   - Read-only LBA anchoring, slot budget guard, deterministic PRNG
 *   - Zero-HoL out-of-order sliding-window completion harvester & batched doorbell planner
 *   - Dynamic tail-aware UTRD DW0 bit-24 (I) gate (eliminates 40 us UTRIACR tail stall)
 *   - Non-destructive VFS temporary-file write benchmark path whitelist & 4K stamp/verify helpers
 *   - Overflow-safe MB/s, IOPS, p99 helpers
 * Shared between ShengUfs, NuwaUfsVfsWriteBench.h, and host ASan+UBSan unit tests. Zero MMIO access. */
#ifndef NUWA_UFS_BENCH_CORE_H
#define NUWA_UFS_BENCH_CORE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef KERNEL
#include <stdio.h>
#endif

#define NUWA_UFS_BENCH_MAX_QD         16u
#define NUWA_UFS_BENCH_HARD_MAX_QD    24u /* Always reserves >= 7 slots + slot 31 panic */
#define NUWA_UFS_BENCH_WINDOW_BLOCKS  16384u /* 64 MiB @ 4 KiB blocks */

#define NUWA_UFS_WBENCH_MAGIC         0x4e555742u /* "NUWB" */
#define NUWA_UFS_WBENCH_MAX_FILES     16u

static inline uint32_t nuwa_ufs_bench_xorshift32(uint32_t *state) {
    uint32_t x = *state;
    if (x == 0u) x = 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline uint32_t nuwa_ufs_bench_clamp_qd(uint32_t qd) {
    if (qd < 1u) return 1u;
    if (qd > NUWA_UFS_BENCH_HARD_MAX_QD) return NUWA_UFS_BENCH_HARD_MAX_QD;
    return qd;
}

/* Returns a strictly bounded read-only LBA inside [base, base + win_blocks - count].
 * Returns 0 on invalid geometry. */
static inline int nuwa_ufs_bench_pick_lba(uint64_t base, uint64_t image_blocks,
                                          uint32_t count, uint32_t seq_idx,
                                          int is_random, uint32_t *prng,
                                          uint64_t *out_lba) {
    if (!out_lba || count == 0u) return 0;
    uint64_t win = image_blocks < (uint64_t)NUWA_UFS_BENCH_WINDOW_BLOCKS
                       ? image_blocks
                       : (uint64_t)NUWA_UFS_BENCH_WINDOW_BLOCKS;
    if (win < (uint64_t)count) return 0;
    uint64_t span = win - (uint64_t)count + 1ULL;
    uint64_t off = 0ULL;
    if (is_random) {
        if (!prng) return 0;
        off = (uint64_t)nuwa_ufs_bench_xorshift32(prng) % span;
    } else {
        uint64_t stride = ((uint64_t)seq_idx * (uint64_t)count);
        off = (stride + (uint64_t)count <= win) ? stride : (stride % span);
    }
    if (off > UINT64_MAX - base) return 0;
    *out_lba = base + off;
    return 1;
}

/* Zero-HoL out-of-order sliding-window completion harvester & batched doorbell state machine.
 * Prevents the zombie-slot bug where sequential k=0..qd await left slots 1..15 unharvested. */
struct nuwa_ufs_bench_win {
    uint32_t qd;
    uint32_t total_ops;
    uint32_t issued;
    uint32_t completed;
    uint32_t inflight;
    uint32_t free_bench_mask;
    uint32_t active_hw_mask;
    uint32_t hw_bits[NUWA_UFS_BENCH_HARD_MAX_QD];
    int8_t   entry_to_bench[32];
};

static inline int nuwa_ufs_bench_win_init(struct nuwa_ufs_bench_win *w,
                                          uint32_t qd,
                                          uint32_t total_ops,
                                          const uint32_t *hw_entries) {
    if (!w || !hw_entries || qd == 0u || qd > NUWA_UFS_BENCH_HARD_MAX_QD) return 0;
    memset(w, 0, sizeof(*w));
    for (uint32_t e = 0u; e < 32u; ++e) w->entry_to_bench[e] = -1;
    for (uint32_t k = 0u; k < qd; ++k) {
        const uint32_t e = hw_entries[k];
        if (e >= 31u || w->entry_to_bench[e] >= 0) return 0; /* panic slot 31 or duplicate forbidden */
        w->hw_bits[k] = 1u << e;
        w->entry_to_bench[e] = (int8_t)k;
    }
    w->qd = qd;
    w->total_ops = total_ops;
    w->free_bench_mask = (qd == 32u) ? 0xffffffffu : ((1u << qd) - 1u);
    return 1;
}

/* Claims one idle bench slot [0..qd-1] for the next operation.
 * Returns the hardware doorbell bit (1u << entry) on success, or 0u when window full / all ops issued. */
static inline uint32_t nuwa_ufs_bench_win_take_free(struct nuwa_ufs_bench_win *w,
                                                    uint32_t *out_k,
                                                    uint32_t *out_op_idx) {
    if (!w || !out_k || !out_op_idx) return 0u;
    if (w->issued >= w->total_ops || w->free_bench_mask == 0u) return 0u;
    const uint32_t k = (uint32_t)__builtin_ctz(w->free_bench_mask);
    const uint32_t hw_bit = w->hw_bits[k];
    w->free_bench_mask &= ~(1u << k);
    w->active_hw_mask |= hw_bit;
    w->inflight++;
    *out_k = k;
    *out_op_idx = w->issued++;
    return hw_bit;
}

/* Aborts a claimed slot that could not be rung (counts op as completed so loop terminates cleanly). */
static inline void nuwa_ufs_bench_win_abort_slot(struct nuwa_ufs_bench_win *w, uint32_t k) {
    if (!w || k >= w->qd) return;
    const uint32_t hw_bit = w->hw_bits[k];
    if ((w->active_hw_mask & hw_bit) == 0u) return;
    w->active_hw_mask &= ~hw_bit;
    w->free_bench_mask |= (1u << k);
    if (w->inflight > 0u) w->inflight--;
    w->completed++;
}

/* O(1) out-of-order hardware completion mask from live UTRLDBR (0x58). */
static inline uint32_t nuwa_ufs_bench_win_done_hw(const struct nuwa_ufs_bench_win *w,
                                                  uint32_t utrldbr) {
    if (!w) return 0u;
    return w->active_hw_mask & ~utrldbr;
}

/* Releases one completed hardware entry back to free_bench_mask and increments completed.
 * Returns the bench slot index k in [0..qd-1], or -1 on invalid entry. */
static inline int nuwa_ufs_bench_win_release_hw_entry(struct nuwa_ufs_bench_win *w,
                                                      uint32_t hw_entry) {
    if (!w || hw_entry >= 32u) return -1;
    const int k = (int)w->entry_to_bench[hw_entry];
    if (k < 0 || (uint32_t)k >= w->qd) return -1;
    const uint32_t hw_bit = w->hw_bits[k];
    if ((w->active_hw_mask & hw_bit) == 0u) return -1;
    w->active_hw_mask &= ~hw_bit;
    w->free_bench_mask |= (1u << (uint32_t)k);
    if (w->inflight > 0u) w->inflight--;
    w->completed++;
    return k;
}

/* Re-claims exact bench slot k for an immediate SCSI BUSY / TASK_SET_FULL retry without advancing issued/completed. */
static inline uint32_t nuwa_ufs_bench_win_reissue_slot(struct nuwa_ufs_bench_win *w, uint32_t k) {
    if (!w || k >= w->qd) return 0u;
    if ((w->free_bench_mask & (1u << k)) == 0u || w->completed == 0u) return 0u;
    const uint32_t hw_bit = w->hw_bits[k];
    w->free_bench_mask &= ~(1u << k);
    w->active_hw_mask |= hw_bit;
    w->inflight++;
    w->completed--;
    return hw_bit;
}

/* Tail-aware UTRD DW0 bit-24 (I) gate for batched sliding-window runs:
 * Coalesces interrupts (I=0) when queue is saturated and plenty of ops remain,
 * but forces immediate IRQ (I=1) when inflight < thresh OR tail ops remaining <= thresh
 * so the final partial batch never waits 40 us for UTRIACR IATOVAL. */
static inline int nuwa_ufs_bench_want_imm_irq(int iacr_enabled,
                                              uint32_t remaining_to_issue,
                                              uint32_t inflight_after_issue,
                                              uint32_t thresh) {
    if (!iacr_enabled) return 1;
    if (thresh < 1u) thresh = 1u;
    if (inflight_after_issue < thresh) return 1;
    if (remaining_to_issue < thresh) return 1;
    return 0;
}

/* Overflow-safe MB/s (1 MiB = 1048576 B) from bytes and elapsed microseconds. */
static inline uint32_t nuwa_ufs_bench_mb_s(uint64_t bytes, uint64_t elapsed_us) {
    if (elapsed_us == 0ULL || bytes == 0ULL) return 0u;
    /* (bytes * 1000000) / (1048576 * elapsed_us) == (bytes * 15625) / (16384 * elapsed_us) */
    unsigned __int128 num = (unsigned __int128)bytes * 15625u;
    unsigned __int128 den = (unsigned __int128)elapsed_us * 16384u;
    unsigned __int128 val = num / den;
    if (val > 0xffffffffu) return 0xffffffffu;
    return (uint32_t)val;
}

/* Overflow-safe IOPS from ops count and elapsed microseconds. */
static inline uint32_t nuwa_ufs_bench_iops(uint64_t ops, uint64_t elapsed_us) {
    if (elapsed_us == 0ULL || ops == 0ULL) return 0u;
    unsigned __int128 num = (unsigned __int128)ops * 1000000u;
    unsigned __int128 val = num / (unsigned __int128)elapsed_us;
    if (val > 0xffffffffu) return 0xffffffffu;
    return (uint32_t)val;
}

/* Simple insertion sort for small latency sample arrays (e.g. <= 512 samples) to compute p99. */
static inline uint32_t nuwa_ufs_bench_p99_us(uint32_t *samples, uint32_t n) {
    if (!samples || n == 0u) return 0u;
    for (uint32_t i = 1u; i < n; ++i) {
        uint32_t key = samples[i];
        uint32_t j = i;
        while (j > 0u && samples[j - 1u] > key) {
            samples[j] = samples[j - 1u];
            --j;
        }
        samples[j] = key;
    }
    uint32_t idx = (n * 99u) / 100u;
    if (idx >= n) idx = n - 1u;
    return samples[idx];
}

/* Strict VFS path guard for non-destructive write benchmark:
 * ONLY permits "/private/var/tmp/nuwa_ufs_wbench.bin" or "/private/var/tmp/nuwa_ufs_wb_XX.tmp" (00..15).
 * Rejects any traversal, raw /dev/disk node, or non-scratch path. */
static inline int nuwa_ufs_wbench_path_ok(const char *path) {
    if (!path) return 0;
    if (strcmp(path, "/private/var/tmp/nuwa_ufs_wbench.bin") == 0) return 1;
    const char *pfx = "/private/var/tmp/nuwa_ufs_wb_";
    const size_t plen = 29u; /* strlen(pfx) */
    if (strncmp(path, pfx, plen) != 0) return 0;
    if (path[plen] < '0' || path[plen] > '1') return 0;
    if (path[plen + 1u] < '0' || path[plen + 1u] > '9') return 0;
    const unsigned idx = (unsigned)(path[plen] - '0') * 10u + (unsigned)(path[plen + 1u] - '0');
    if (idx >= NUWA_UFS_WBENCH_MAX_FILES) return 0;
    return strcmp(path + plen + 2u, ".tmp") == 0 ? 1 : 0;
}

/* Deterministic 4 KiB page stamp & integrity check for VFS write-back verification. */
static inline void nuwa_ufs_wbench_fill_page(uint8_t *page4k,
                                             uint32_t file_id,
                                             uint32_t page_idx,
                                             uint32_t gen) {
    if (!page4k) return;
    uint32_t *w = (uint32_t *)(void *)page4k;
    uint32_t rng = NUWA_UFS_WBENCH_MAGIC ^ (file_id * 0x9e3779b9u) ^ (page_idx * 0x85ebca6bu) ^ gen;
    w[0] = NUWA_UFS_WBENCH_MAGIC;
    w[1] = file_id;
    w[2] = page_idx;
    w[3] = gen;
    uint32_t csum = w[0] ^ w[1] ^ w[2] ^ w[3];
    for (uint32_t i = 4u; i < 1023u; ++i) {
        const uint32_t v = nuwa_ufs_bench_xorshift32(&rng);
        w[i] = v;
        csum = (csum << 5) | (csum >> 27);
        csum ^= v;
    }
    w[1023] = csum;
}

static inline int nuwa_ufs_wbench_verify_page(const uint8_t *page4k,
                                              uint32_t file_id,
                                              uint32_t page_idx,
                                              uint32_t gen) {
    if (!page4k) return 0;
    const uint32_t *w = (const uint32_t *)(const void *)page4k;
    if (w[0] != NUWA_UFS_WBENCH_MAGIC || w[1] != file_id || w[2] != page_idx || w[3] != gen) {
        return 0;
    }
    uint32_t rng = NUWA_UFS_WBENCH_MAGIC ^ (file_id * 0x9e3779b9u) ^ (page_idx * 0x85ebca6bu) ^ gen;
    uint32_t csum = w[0] ^ w[1] ^ w[2] ^ w[3];
    for (uint32_t i = 4u; i < 1023u; ++i) {
        const uint32_t v = nuwa_ufs_bench_xorshift32(&rng);
        if (w[i] != v) return 0;
        csum = (csum << 5) | (csum >> 27);
        csum ^= v;
    }
    return w[1023] == csum ? 1 : 0;
}

struct nuwa_ufs_bench_result {
    int status; /* 0 = ok, negative errno otherwise */
    uint32_t seq_qd1_mbs;
    uint32_t seq_qd16_mbs;
    uint32_t rand4k_qd1_iops;
    uint32_t rand4k_qd1_avg_us;
    uint32_t rand4k_qd1_p99_us;
    uint32_t rand4k_qd16_iops;
    uint32_t rand4k_qd16_avg_us;
    uint32_t errors;
};

struct nuwa_ufs_wbench_result {
    int status;
    uint32_t sync_seq128k_mbs;
    uint32_t async_seq128k_mbs;
    uint32_t sync_w4k_qd16_iops;
    uint32_t async_w4k_qd1_iops;
    uint32_t async_w4k_qd16_iops;
    uint32_t verify_errors;
    uint64_t aq_w_delta;
};

#ifndef KERNEL
static inline int nuwa_ufs_format_wbench_line(char *buf, size_t cap,
                                              const struct nuwa_ufs_wbench_result *r) {
    if (!buf || cap == 0u || !r) return 0;
    int n = snprintf(buf, cap,
                     "UFS_WBENCH rc=%d sync_seq=%uMB/s async_seq=%uMB/s "
                     "sync_w4k16=%uIOPS async_w4k1=%uIOPS async_w4k16=%uIOPS "
                     "verr=%u aqw_dt=%llu",
                     r->status, r->sync_seq128k_mbs, r->async_seq128k_mbs,
                     r->sync_w4k_qd16_iops, r->async_w4k_qd1_iops, r->async_w4k_qd16_iops,
                     r->verify_errors, (unsigned long long)r->aq_w_delta);
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    if ((size_t)n >= cap) return (int)(cap - 1u);
    return n;
}
#endif

#endif /* NUWA_UFS_BENCH_CORE_H */

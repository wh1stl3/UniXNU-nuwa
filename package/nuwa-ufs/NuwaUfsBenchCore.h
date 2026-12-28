/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C read-only UFS microbenchmark core (LBA anchoring, slot budget guard,
 * deterministic PRNG, and overflow-safe MB/s, IOPS, p99 helpers).
 * Shared between ShengUfs and host ASan+UBSan unit tests. Zero MMIO access. */
#ifndef NUWA_UFS_BENCH_CORE_H
#define NUWA_UFS_BENCH_CORE_H

#include <stdint.h>

#define NUWA_UFS_BENCH_MAX_QD         16u
#define NUWA_UFS_BENCH_HARD_MAX_QD    24u /* Always reserves >= 6 slots + slot 31 panic */
#define NUWA_UFS_BENCH_WINDOW_BLOCKS  16384u /* 64 MiB @ 4 KiB blocks */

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

#endif /* NUWA_UFS_BENCH_CORE_H */

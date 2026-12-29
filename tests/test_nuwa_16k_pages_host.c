/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host C ASan+UBSan unit test for Wave 1 native 16 KiB CPU + 4 KiB SMMU migration (#55). */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../package/common/NuwaGpuLedgerPolicy.h"

#define PAGE_SIZE_16K 16384u
#define PAGE_MASK_16K (PAGE_SIZE_16K - 1u)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/* Mirror of cshash-timebase-fixup-revalidation.patch matching & restore logic for 16K pages. */
static bool
cs_tb_abs_match_at(uint64_t offset, const uint8_t *source, size_t length, size_t at)
{
    static const uint32_t patched[10] = {
        0xd5033fdfu, 0xf9400061u, 0xd53be040u, 0xf9400062u, 0xeb02003fu,
        0x54ffff81u, 0x8b400800u, 0x8b010000u, 0xd65f03c0u, 0xd53be0c0u,
    };
    if (at > length || length - at < sizeof(patched)) {
        return false;
    }
    if (((offset + at) & (uint64_t)PAGE_MASK_16K) + sizeof(patched) > PAGE_SIZE_16K) {
        return false;
    }
    uint32_t first_word = 0;
    memcpy(&first_word, source + at, sizeof(first_word));
    if (first_word != patched[0]) {
        return false;
    }
    return memcmp(source + at, patched, sizeof(patched)) == 0;
}

static bool
cs_tb_cont22g_match_at(uint64_t offset, const uint8_t *source, size_t length, size_t at)
{
    static const uint32_t patched_tail[7] = {
        0xd5033fdfu, 0xd53be049u, 0x8b490929u, 0xd503201fu,
        0xf9400d08u, 0x8b090100u, 0xa9417bfdu,
    };
    const size_t seq_bytes = 15u * sizeof(uint32_t);
    if (at > length || length - at < seq_bytes) {
        return false;
    }
    if (((offset + at) & (uint64_t)PAGE_MASK_16K) + seq_bytes > PAGE_SIZE_16K) {
        return false;
    }
    uint32_t first_word = 0;
    memcpy(&first_word, source + at, sizeof(first_word));
    if (first_word != 0x54000101u) {
        return false;
    }
    return memcmp(source + at + 8u * sizeof(uint32_t), patched_tail, sizeof(patched_tail)) == 0;
}

static void
cs_tb_restore_window(uint64_t offset, const uint8_t *source, size_t length,
                     size_t start, size_t part, uint8_t *snapshot)
{
    static const uint32_t abs_orig_tail[3] = { 0x8b010000u, 0xd65f03c0u, 0xf9400061u };
    static const uint32_t cont_orig_branch = 0x54000141u;
    static const uint32_t cont_orig_tail[4] = { 0xd53cfac9u, 0x14000003u, 0xd5033fdfu, 0xd53be049u };
    const size_t abs_bytes = 10u * sizeof(uint32_t);
    const size_t abs_tail_off = 6u * sizeof(uint32_t);
    const size_t abs_tail_end = abs_tail_off + sizeof(abs_orig_tail);
    if (length < abs_bytes) {
        return;
    }
    const size_t rem = (size_t)(offset & 3ULL);
    const size_t first_at = rem == 0u ? 0u : 4u - rem;
    const size_t win_end = start + part;
    for (size_t at = first_at; at <= length - abs_bytes; at += sizeof(uint32_t)) {
        if (at + abs_tail_end > start && at + abs_tail_off < win_end &&
            cs_tb_abs_match_at(offset, source, length, at)) {
            const size_t mod_start = at + abs_tail_off;
            const size_t first = MAX(mod_start, start);
            const size_t last = MIN(at + abs_tail_end, win_end);
            memcpy(snapshot + (first - start),
                   (const uint8_t *)abs_orig_tail + (first - mod_start), last - first);
        }
        if (at + 12u * sizeof(uint32_t) > start && at < win_end &&
            cs_tb_cont22g_match_at(offset, source, length, at)) {
            if (at + sizeof(uint32_t) > start && at < win_end) {
                const size_t first = MAX(at, start);
                const size_t last = MIN(at + sizeof(uint32_t), win_end);
                memcpy(snapshot + (first - start),
                       (const uint8_t *)&cont_orig_branch + (first - at), last - first);
            }
            const size_t mod_start = at + 8u * sizeof(uint32_t);
            const size_t mod_end = mod_start + sizeof(cont_orig_tail);
            if (mod_end > start && mod_start < win_end) {
                const size_t first = MAX(mod_start, start);
                const size_t last = MIN(mod_end, win_end);
                memcpy(snapshot + (first - start),
                       (const uint8_t *)cont_orig_tail + (first - mod_start), last - first);
            }
        }
    }
}

static size_t
adreno_backing_bytes_16k(size_t bytes)
{
    const size_t cpu = PAGE_SIZE_16K;
    return (bytes + cpu - 1u) & ~(cpu - 1u);
}

static uint32_t
outside_pages_to_mb(uint32_t pages, uint32_t page_shift)
{
    return (uint32_t)(((uint64_t)pages << page_shift) >> 20);
}

struct prd_entry {
    uint64_t addr;
    uint32_t bytes;
};

static unsigned
build_ufs_prds_4k(const uint64_t *phys_segs, const uint32_t *seg_lens, unsigned nsegs,
                  struct prd_entry *out, unsigned max_prds)
{
    const uint32_t prd_max = 262144u;
    unsigned count = 0u;
    for (unsigned s = 0u; s < nsegs; ++s) {
        uint64_t phys = phys_segs[s];
        uint32_t len = seg_lens[s] & ~4095u;
        if (!phys || (phys & 4095u) || len < 4096u) {
            return 0u;
        }
        while (len > 0u) {
            uint32_t piece = len > prd_max ? prd_max : len;
            if (count > 0u && out[count - 1u].addr + out[count - 1u].bytes == phys &&
                out[count - 1u].bytes + piece <= prd_max) {
                out[count - 1u].bytes += piece;
            } else {
                if (count == max_prds) {
                    return 0u;
                }
                out[count].addr = phys;
                out[count].bytes = piece;
                count++;
            }
            phys += piece;
            len -= piece;
        }
    }
    return count;
}

static void
test_timebase_revalidation_16k(void)
{
    static const uint32_t abs_orig[10] = {
        0xd5033fdfu, 0xf9400061u, 0xd53be040u, 0xf9400062u, 0xeb02003fu,
        0x54ffff81u, 0x8b010000u, 0xd65f03c0u, 0xf9400061u, 0xd53be0c0u,
    };
    static const uint32_t abs_patched[10] = {
        0xd5033fdfu, 0xf9400061u, 0xd53be040u, 0xf9400062u, 0xeb02003fu,
        0x54ffff81u, 0x8b400800u, 0x8b010000u, 0xd65f03c0u, 0xd53be0c0u,
    };
    static const uint32_t cont_orig[15] = {
        0x54000141u, 0x11111111u, 0x22222222u, 0x33333333u,
        0x44444444u, 0x55555555u, 0x66666666u, 0x77777777u,
        0xd53cfac9u, 0x14000003u, 0xd5033fdfu, 0xd53be049u,
        0xf9400d08u, 0x8b090100u, 0xa9417bfdu,
    };
    static const uint32_t cont_patched[15] = {
        0x54000101u, 0x11111111u, 0x22222222u, 0x33333333u,
        0x44444444u, 0x55555555u, 0x66666666u, 0x77777777u,
        0xd5033fdfu, 0xd53be049u, 0x8b490929u, 0xd503201fu,
        0xf9400d08u, 0x8b090100u, 0xa9417bfdu,
    };

    uint8_t *page = (uint8_t *)calloc(1, PAGE_SIZE_16K);
    uint8_t *restored = (uint8_t *)calloc(1, PAGE_SIZE_16K);
    uint8_t *expected = (uint8_t *)calloc(1, PAGE_SIZE_16K);
    assert(page && restored && expected);

    /* Place abs_routine straddling the 256-byte snapshot boundary (0xfe0..0x108 -> tail crosses 0x100) */
    memcpy(page + 0x0e0u, abs_patched, sizeof(abs_patched));
    memcpy(expected + 0x0e0u, abs_orig, sizeof(abs_orig));

    /* Place 22G100 cont_tail straddling a 256-byte boundary (0x1f0..0x22c -> branch + tail split) */
    memcpy(page + 0x1f0u, cont_patched, sizeof(cont_patched));
    memcpy(expected + 0x1f0u, cont_orig, sizeof(cont_orig));

    for (size_t start = 0; start < PAGE_SIZE_16K; start += 256u) {
        const size_t part = MIN(256u, PAGE_SIZE_16K - start);
        memcpy(restored + start, page + start, part);
        cs_tb_restore_window(0x120000ULL, page, PAGE_SIZE_16K, start, part, restored + start);
    }
    assert(memcmp(restored, expected, PAGE_SIZE_16K) == 0);

    /* Cross-page boundary rejection: routine placed at 16K - 20 bytes must NOT match. */
    uint8_t *cross = (uint8_t *)calloc(1, PAGE_SIZE_16K + 64u);
    assert(cross);
    memcpy(cross + PAGE_SIZE_16K - 20u, abs_patched, sizeof(abs_patched));
    assert(!cs_tb_abs_match_at(0x120000ULL, cross, PAGE_SIZE_16K + 64u, PAGE_SIZE_16K - 20u));
    memcpy(cross + PAGE_SIZE_16K - 24u, cont_patched, sizeof(cont_patched));
    assert(!cs_tb_cont22g_match_at(0x120000ULL, cross, PAGE_SIZE_16K + 64u, PAGE_SIZE_16K - 24u));

    free(cross);
    free(expected);
    free(restored);
    free(page);
}

static void
test_adreno_and_outside_16k(void)
{
    assert(adreno_backing_bytes_16k(4096u) == 16384u);
    assert(adreno_backing_bytes_16k(8192u) == 16384u);
    assert(adreno_backing_bytes_16k(12288u) == 16384u);
    assert(adreno_backing_bytes_16k(16384u) == 16384u);
    assert(adreno_backing_bytes_16k(20480u) == 32768u);

    /* 393,216 pages * 16 KiB = 6144 MiB; 393,216 * 4 KiB = 1536 MiB */
    assert(outside_pages_to_mb(393216u, 14u) == 6144u);
    assert(outside_pages_to_mb(393216u, 12u) == 1536u);
    assert(nuwa_gpu_pages_to_mb(65536u, 14u) == 1024u);
    assert(nuwa_gpu_pages_to_mb(65536u, 12u) == 256u);
    assert(nuwa_gpu_pages_to_mb(262144u, 14u) == 4096u);
}

static void
test_ufs_prdt_16k_segments(void)
{
    struct prd_entry prds[8];
    /* Single 16 KiB CPU page splits cleanly into 1 merged PRD covering 4 x 4 KiB UFS LBAs. */
    const uint64_t p1[1] = { 0x80004000ULL };
    const uint32_t l1[1] = { 16384u };
    assert(build_ufs_prds_4k(p1, l1, 1u, prds, 8u) == 1u);
    assert(prds[0].addr == 0x80004000ULL && prds[0].bytes == 16384u);

    /* Two non-contiguous 16 KiB CPU pages yield 2 PRDs of 16 KiB each (8 LBAs total). */
    const uint64_t p2[2] = { 0x80004000ULL, 0x80020000ULL };
    const uint32_t l2[2] = { 16384u, 16384u };
    assert(build_ufs_prds_4k(p2, l2, 2u, prds, 8u) == 2u);
    assert(prds[0].bytes == 16384u && prds[1].bytes == 16384u);

    /* Two adjacent 16 KiB CPU pages merge into a single 32 KiB PRD. */
    const uint64_t p3[2] = { 0x80004000ULL, 0x80008000ULL };
    const uint32_t l3[2] = { 16384u, 16384u };
    assert(build_ufs_prds_4k(p3, l3, 2u, prds, 8u) == 1u);
    assert(prds[0].addr == 0x80004000ULL && prds[0].bytes == 32768u);

    /* Unaligned segment is rejected for zero-copy fallback. */
    const uint64_t p4[1] = { 0x80004800ULL };
    assert(build_ufs_prds_4k(p4, l1, 1u, prds, 8u) == 0u);
}

int
main(void)
{
    test_timebase_revalidation_16k();
    test_adreno_and_outside_16k();
    test_ufs_prdt_16k_segments();
    puts("PASS: test_nuwa_16k_pages_host (timebase abs+cont22g, adreno 16K, outside MiB, ufs PRDT)");
    return 0;
}

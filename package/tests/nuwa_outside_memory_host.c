// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan test for xnu-12377 nuwa-window-outside-memory-adoption cluster selection,
// in-window exclusion, reserved/MMIO filtering, and 2 MiB batch adoption across 8G/12G/16G maps.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PAGE_SIZE 4096ULL
#define PAGE_SHIFT 12U
#define PAGE_MASK (PAGE_SIZE - 1ULL)
#define ARM_TT_TWIG_OFFMASK ((2ULL << 20) - 1ULL)
#define ARM_VM_OUTSIDE_RANGES 64U
#define ARM_VM_OUTSIDE_MAX_SPAN ((uint64_t)8 << 30)

typedef struct {
    uint64_t base;
    uint64_t end;
} Range;

typedef struct {
    Range table[ARM_VM_OUTSIDE_RANGES];
    unsigned count;
    uint64_t out_base;
    uint64_t out_end;
} State;

static bool read_pair(const uint64_t *pairs, unsigned n_pairs, unsigned idx, uint64_t *base, uint64_t *end) {
    if (!pairs || idx >= n_pairs) return false;
    uint64_t b = pairs[idx * 2];
    uint64_t sz = pairs[idx * 2 + 1];
    *base = b;
    *end = (sz == 0 || sz > UINT64_MAX - b) ? b : (b + sz);
    return true;
}

static void add_range(State *st, uint64_t base, uint64_t end,
                      const uint64_t *res, unsigned n_res, unsigned from) {
    uint64_t rb, re;
    for (unsigned i = from; read_pair(res, n_res, i, &rb, &re); ++i) {
        if (re <= rb || re <= base || rb >= end) continue;
        if (base < rb) add_range(st, base, rb, res, n_res, i + 1);
        if (end > re) add_range(st, re, end, res, n_res, i + 1);
        return;
    }
    base = (base + PAGE_MASK) & ~PAGE_MASK;
    end &= ~PAGE_MASK;
    if (base >= end || st->count >= ARM_VM_OUTSIDE_RANGES) return;
    st->table[st->count++] = (Range){base, end};
}

static void select_cluster(State *st, uint64_t gPhysBase, uint64_t mem_size,
                           const uint64_t *pairs, unsigned n_pairs,
                           const uint64_t *res, unsigned n_res) {
    memset(st, 0, sizeof(*st));
    const uint64_t win_end = gPhysBase + mem_size;
    uint64_t base, end;
    for (unsigned i = 0; read_pair(pairs, n_pairs, i, &base, &end); ++i) {
        if (end <= base || base < 0x80000000ULL) continue;
        if (end <= gPhysBase || base >= win_end) {
            add_range(st, base, end, res, n_res, 0);
        } else {
            if (base < gPhysBase) add_range(st, base, gPhysBase, res, n_res, 0);
            if (end > win_end) add_range(st, win_end, end, res, n_res, 0);
        }
    }
    if (!st->count) return;
    for (unsigned i = 1; i < st->count; ++i) {
        Range cur = st->table[i];
        unsigned j = i;
        while (j > 0 && st->table[j - 1].base > cur.base) {
            st->table[j] = st->table[j - 1];
            --j;
        }
        st->table[j] = cur;
    }
    unsigned best_s = 0, best_e = 0;
    uint64_t best_bytes = 0, best_low = 0, best_high = 0;
    for (unsigned i = 0; i < st->count; ++i) {
        const bool is_below = (st->table[i].end <= gPhysBase);
        uint64_t c_low = st->table[i].base & ~ARM_TT_TWIG_OFFMASK;
        if (!is_below && c_low < win_end) {
            c_low = (win_end + ARM_TT_TWIG_OFFMASK) & ~ARM_TT_TWIG_OFFMASK;
        }
        uint64_t total = 0;
        for (unsigned j = i; j < st->count; ++j) {
            if (is_below != (st->table[j].end <= gPhysBase)) break;
            uint64_t c_high = (st->table[j].end + ARM_TT_TWIG_OFFMASK) & ~ARM_TT_TWIG_OFFMASK;
            if (is_below && c_high > gPhysBase) c_high = gPhysBase & ~ARM_TT_TWIG_OFFMASK;
            if (c_high <= c_low) break;
            bool clamped = false;
            if (c_high - c_low > ARM_VM_OUTSIDE_MAX_SPAN) {
                c_high = c_low + ARM_VM_OUTSIDE_MAX_SPAN;
                clamped = true;
            }
            uint64_t r_end = st->table[j].end;
            if (r_end > c_high) r_end = c_high;
            if (r_end > st->table[j].base) total += r_end - st->table[j].base;
            if (total > best_bytes) {
                best_bytes = total;
                best_s = i;
                best_e = j + 1;
                best_low = c_low;
                best_high = c_high;
            }
            if (clamped) break;
        }
    }
    if (!best_bytes) { st->count = 0; return; }
    unsigned kept = 0;
    for (unsigned i = best_s; i < best_e; ++i) {
        Range r = st->table[i];
        if (r.base < best_low) r.base = best_low;
        if (r.end > best_high) r.end = best_high;
        if (r.base < r.end) st->table[kept++] = r;
    }
    st->count = kept;
    st->out_base = best_low;
    st->out_end = best_high;
}

static uint64_t sum_bytes(const State *st) {
    uint64_t total = 0;
    for (unsigned i = 0; i < st->count; ++i) total += st->table[i].end - st->table[i].base;
    return total;
}

static void count_batch_2m(const State *st, uint64_t *n_2m, uint64_t *n_64k, uint64_t *n_4k) {
    *n_2m = *n_64k = *n_4k = 0;
    for (unsigned i = 0; i < st->count; ++i) {
        uint64_t pa = st->table[i].base;
        while (pa < st->table[i].end) {
            if (((pa & ((512ULL << PAGE_SHIFT) - 1)) == 0) && st->table[i].end - pa >= (512ULL << PAGE_SHIFT)) {
                ++*n_2m; pa += 512ULL << PAGE_SHIFT;
            } else if (((pa & ((16ULL << PAGE_SHIFT) - 1)) == 0) && st->table[i].end - pa >= (16ULL << PAGE_SHIFT)) {
                ++*n_64k; pa += 16ULL << PAGE_SHIFT;
            } else {
                ++*n_4k; pa += PAGE_SIZE;
            }
        }
    }
}

int main(void) {
    const uint64_t win_base = 0x8c0004000ULL;
    const uint64_t win_size = 0x100000000ULL; // 4 GiB static window
    const uint64_t reserved[] = {
        0xb8000000ULL, 0x02b00000ULL, // splash
        0xd0000000ULL, 0x01000000ULL, // audio + sensors DMA
    };
    State st;

    // 1. 8 GB SKU: 4 GiB static + ~3 GiB free above win_end + low MMIO ignored
    {
        const uint64_t map8[] = {
            0x10000000ULL, 0x10000000ULL, // < 0x80000000 MMIO/low: MUST skip
            0x9c0004000ULL, 0xc0000000ULL, // 3 GiB above window
        };
        select_cluster(&st, win_base, win_size, map8, 2, reserved, 2);
        assert(st.count == 1);
        assert(st.out_base >= win_base + win_size);
        assert(sum_bytes(&st) <= (0xc0000000ULL));
        assert(sum_bytes(&st) >= (0xbfe00000ULL));
        uint64_t b2, b64, b4;
        count_batch_2m(&st, &b2, &b64, &b4);
        assert(b2 > 1500);
    }

    // 2. 12 GB SKU (nuwa <nuwa-serial>): 4 GiB static + ~6.8 GiB above win_end (avoiding top reserved)
    {
        const uint64_t map12[] = {
            0x80000000ULL, 0x40000000ULL,  // 1 GiB low DRAM (smaller than high bank)
            0x9c0004000ULL, 0x1b0000000ULL, // 6.75 GiB above window
        };
        select_cluster(&st, win_base, win_size, map12, 2, reserved, 2);
        assert(st.count == 1);
        assert(st.out_base >= win_base + win_size);
        assert(sum_bytes(&st) >= 0x1afe00000ULL);
        assert(st.out_end - st.out_base <= ARM_VM_OUTSIDE_MAX_SPAN);
        uint64_t b2, b64, b4;
        count_batch_2m(&st, &b2, &b64, &b4);
        assert(b2 > 3400);
    }

    // 3. 16 GB SKU: capped cleanly to <= 8 GiB outside span without overflow or window overlap
    {
        const uint64_t map16[] = {
            0x9c0004000ULL, 0x2c0000000ULL, // 11 GiB above window -> capped at 8 GiB span
        };
        select_cluster(&st, win_base, win_size, map16, 1, reserved, 2);
        assert(st.out_end - st.out_base <= ARM_VM_OUTSIDE_MAX_SPAN);
        assert(st.out_base >= win_base + win_size);
    }

    // 4. In-window overlap + reserved carving: excludes static window and reserved ranges strictly
    {
        const uint64_t map_overlap[] = {
            0xb0000000ULL, 0x30000000ULL, // crosses splash 0xb8000000 and audio 0xd0000000
            0x8c0004000ULL, 0x100000000ULL, // exact static window -> excluded
        };
        select_cluster(&st, win_base, win_size, map_overlap, 2, reserved, 2);
        for (unsigned i = 0; i < st.count; ++i) {
            assert(st.table[i].end <= 0xb8000000ULL || st.table[i].base >= 0xbab00000ULL);
            assert(st.table[i].end <= 0xd0000000ULL || st.table[i].base >= 0xd1000000ULL);
            assert(st.table[i].end <= win_base || st.table[i].base >= win_base + win_size);
        }
    }

    printf("PASS: nuwa_outside_memory_host (8G/12G/16G + overlap + reserved + 2MiB batch)\n");
    return 0;
}

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C 64-slot static boot-timing recorder and 0.1s two-phase table formatter (#9).
 * Shared between BootProgress.c / LegacyDisplayProbe.cpp / NuwaUsbDebug.cpp and host tests.
 * Zero heap allocation, lock-free slot claim via atomic fetch-add. */
#ifndef NUWA_BOOT_TIMING_CORE_H
#define NUWA_BOOT_TIMING_CORE_H

#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif
#include <string.h>

#define NUWA_BT_MAX_SLOTS 64u
#define NUWA_BT_NAME_LEN  24u

#define NUWA_BT_PHASE_STAGE1 1u /* Progress Bar: UEFI -> XNU -> UFS -> Data/Overlay -> launchd -> handoff */
#define NUWA_BT_PHASE_STAGE2 2u /* Apple Logo -> lsd/daemons -> Metal -> Lockscreen Ready */

struct nuwa_bt_entry {
    uint64_t cntpct;
    uint16_t phase;
    uint16_t flags;
    char name[NUWA_BT_NAME_LEN];
};

struct nuwa_bt_table {
    uint64_t epoch_cntpct;
    uint64_t cntfrq;
    uint32_t count;
    uint32_t handoff_idx; /* index+1 of stage1->stage2 handoff, 0 if not yet seen */
    struct nuwa_bt_entry entries[NUWA_BT_MAX_SLOTS];
};

static inline void nuwa_bt_copy_name(char dst[NUWA_BT_NAME_LEN], const char *src) {
    size_t i = 0u;
    if (src) {
        while (i + 1u < NUWA_BT_NAME_LEN && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < NUWA_BT_NAME_LEN) dst[i++] = '\0';
}

/* Convert counter ticks to milliseconds (rounded to nearest ms) without 64-bit overflow. */
static inline uint64_t nuwa_bt_ticks_to_ms(uint64_t ticks, uint64_t cntfrq) {
    if (cntfrq == 0ULL) return 0ULL;
    unsigned __int128 num = (unsigned __int128)ticks * 1000u + (cntfrq / 2ULL);
    return (uint64_t)(num / (unsigned __int128)cntfrq);
}

/* Round milliseconds to tenths of a second: sec = tenths / 10, frac = tenths % 10. */
static inline void nuwa_bt_ms_to_ds(uint64_t ms, uint64_t *out_sec, uint64_t *out_tenth) {
    uint64_t tenths = (ms + 50ULL) / 100ULL;
    if (out_sec) *out_sec = tenths / 10ULL;
    if (out_tenth) *out_tenth = tenths % 10ULL;
}

static inline int nuwa_bt_record(struct nuwa_bt_table *t, uint64_t cntpct,
                                 uint16_t phase, uint16_t flags, const char *name) {
    if (!t) return 0;
    uint32_t idx = __atomic_fetch_add(&t->count, 1u, __ATOMIC_RELAXED);
    if (idx >= NUWA_BT_MAX_SLOTS) {
        __atomic_store_n(&t->count, NUWA_BT_MAX_SLOTS, __ATOMIC_RELAXED);
        return 0;
    }
    struct nuwa_bt_entry *e = &t->entries[idx];
    e->cntpct = cntpct;
    e->phase = phase;
    e->flags = flags;
    nuwa_bt_copy_name(e->name, name);
    if (flags == 1u && t->handoff_idx == 0u) {
        __atomic_store_n(&t->handoff_idx, idx + 1u, __ATOMIC_RELEASE);
    }
    return 1;
}

static inline int nuwa_bt_format_table(const struct nuwa_bt_table *t, char *buf, size_t cap) {
    if (!t || !buf || cap == 0u) return 0;
    size_t off = 0u;
    uint32_t n = t->count;
    if (n > NUWA_BT_MAX_SLOTS) n = NUWA_BT_MAX_SLOTS;
    int w = snprintf(buf + off, cap - off,
                     "=== BOOT TIME (0.1s, frq=%llu, n=%u) ===\n",
                     (unsigned long long)t->cntfrq, n);
    if (w < 0) return 0;
    off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);

    uint64_t prev_cnt = t->epoch_cntpct;
    uint64_t s1_end_ms = 0ULL;
    uint64_t s2_end_ms = 0ULL;
    uint64_t first_swap_ms = 0ULL;
    for (uint32_t i = 0u; i < n && off + 1u < cap; ++i) {
        const struct nuwa_bt_entry *e = &t->entries[i];
        uint64_t soc_ms = nuwa_bt_ticks_to_ms(e->cntpct, t->cntfrq);
        uint64_t xnu_ms = (e->cntpct >= t->epoch_cntpct)
                              ? nuwa_bt_ticks_to_ms(e->cntpct - t->epoch_cntpct, t->cntfrq)
                              : 0ULL;
        uint64_t dt_ms = (e->cntpct >= prev_cnt)
                             ? nuwa_bt_ticks_to_ms(e->cntpct - prev_cnt, t->cntfrq)
                             : 0ULL;
        prev_cnt = e->cntpct;
        if (t->handoff_idx != 0u) {
            if (i + 1u == t->handoff_idx) s1_end_ms = soc_ms;
        } else if (e->phase == NUWA_BT_PHASE_STAGE1) {
            s1_end_ms = soc_ms;
        }
        if (e->phase == NUWA_BT_PHASE_STAGE2) {
            s2_end_ms = soc_ms;
            if (first_swap_ms == 0ULL && strcmp(e->name, "first_swap") == 0) {
                first_swap_ms = soc_ms;
            }
        }

        uint64_t ss, sf, xs, xf, ds, df;
        nuwa_bt_ms_to_ds(soc_ms, &ss, &sf);
        nuwa_bt_ms_to_ds(xnu_ms, &xs, &xf);
        nuwa_bt_ms_to_ds(dt_ms, &ds, &df);
        w = snprintf(buf + off, cap - off,
                     "S%u %-23s soc=%3llu.%llus xnu=%3llu.%llus dt=%2llu.%llus\n",
                     (unsigned)e->phase, e->name,
                     (unsigned long long)ss, (unsigned long long)sf,
                     (unsigned long long)xs, (unsigned long long)xf,
                     (unsigned long long)ds, (unsigned long long)df);
        if (w < 0) break;
        off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
    }
    if (off + 1u < cap) {
        uint64_t s1s, s1f, s2s, s2f;
        uint64_t s2_target_ms = (first_swap_ms != 0ULL) ? first_swap_ms : s2_end_ms;
        uint64_t s2_dur_ms = (s2_target_ms >= s1_end_ms) ? (s2_target_ms - s1_end_ms) : 0ULL;
        nuwa_bt_ms_to_ds(s1_end_ms, &s1s, &s1f);
        nuwa_bt_ms_to_ds(s2_dur_ms, &s2s, &s2f);
        w = snprintf(buf + off, cap - off,
                     "SUMMARY stage1_bar=%llu.%llus stage2_logo=%llu.%llus\n",
                     (unsigned long long)s1s, (unsigned long long)s1f,
                     (unsigned long long)s2s, (unsigned long long)s2f);
        if (w > 0) off += ((size_t)w < cap - off) ? (size_t)w : (cap - off - 1u);
    }
    return (int)off;
}

struct nuwa_cs4k_snap {
    uint64_t ready_blobs;
    uint64_t parallel_blobs;
    uint64_t full_blocks;
    uint64_t bytes;
    uint64_t read_ticks;
    uint64_t hash_ticks;
    uint64_t wall_ticks;
    uint64_t tb_hz;
};

static inline int nuwa_bt_format_cs4k_line(const struct nuwa_cs4k_snap *cs, char *buf, size_t cap) {
    if (!cs || !buf || cap == 0u) return 0;
    const uint64_t hz = cs->tb_hz;
    const uint64_t wall_ms = nuwa_bt_ticks_to_ms(cs->wall_ticks, hz);
    const uint64_t read_ms = nuwa_bt_ticks_to_ms(cs->read_ticks, hz);
    const uint64_t hash_ms = nuwa_bt_ticks_to_ms(cs->hash_ticks, hz);
    int w = snprintf(buf, cap,
                     "CS4K blobs=%llu par=%llu blocks=%llu MiB=%llu wall=%llums cpu_read=%llums cpu_hash=%llums\n",
                     (unsigned long long)cs->ready_blobs,
                     (unsigned long long)cs->parallel_blobs,
                     (unsigned long long)cs->full_blocks,
                     (unsigned long long)(cs->bytes >> 20),
                     (unsigned long long)wall_ms,
                     (unsigned long long)read_ms,
                     (unsigned long long)hash_ms);
    if (w < 0) {
        buf[0] = '\0';
        return 0;
    }
    return ((size_t)w < cap) ? w : (int)(cap - 1u);
}

static inline int nuwa_bt_format_table_with_cs4k(const struct nuwa_bt_table *t,
                                                 const struct nuwa_cs4k_snap *cs,
                                                 char *buf, size_t cap) {
    int off = nuwa_bt_format_table(t, buf, cap);
    if (off <= 0 || !cs || (size_t)off + 1u >= cap) return off;
    int extra = nuwa_bt_format_cs4k_line(cs, buf + (size_t)off, cap - (size_t)off);
    return (extra > 0) ? (off + extra) : off;
}

/* FNV-1a 64-bit digest helper for warm-boot NGPUADD2 .addon-digest fast-path (#9). */
static inline uint64_t nuwa_addon_fnv1a64(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    if (h == 0ULL) h = 14695981039346656037ULL;
    for (size_t i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

#endif /* NUWA_BOOT_TIMING_CORE_H */

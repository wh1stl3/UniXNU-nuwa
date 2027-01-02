/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 policies for Wave 10 Batch B (#6-#9):
 *   #6 Per-CPU cache-line aligned nuwa_sched_diag counters (no cross-core bounce).
 *   #8 UFS idle watchdog activation + OCS slow-slot defer/yield policy.
 *   #9 Metal cache negative-path VFS lock-free candidate pre-filter.
 * Zero IOKit/kernel headers; tested with ASan+UBSan on host. */
#ifndef NUWA_WAVE10_POLICY_H
#define NUWA_WAVE10_POLICY_H

#include <stdint.h>
#include <stddef.h>

/* ---------------- #6 Per-CPU cache-line aligned sched diag ---------------- */
#define NUWA_SCHED_DIAG_CPUS   8u
#define NUWA_SCHED_DIAG_SLOTS  6u

struct nuwa_sched_diag_line {
    uint32_t c[NUWA_SCHED_DIAG_SLOTS];
    uint32_t pad[10];
} __attribute__((aligned(64)));

static inline void nuwa_sched_diag_pcpu_inc(
    struct nuwa_sched_diag_line *lines,
    uint32_t cpu,
    uint32_t slot)
{
    if (!lines || cpu >= NUWA_SCHED_DIAG_CPUS || slot >= NUWA_SCHED_DIAG_SLOTS) return;
    lines[cpu].c[slot] += 1u;
}

static inline uint32_t nuwa_sched_diag_pcpu_sum(
    const struct nuwa_sched_diag_line *lines,
    uint32_t slot)
{
    if (!lines || slot >= NUWA_SCHED_DIAG_SLOTS) return 0u;
    uint32_t sum = 0u;
    for (uint32_t i = 0u; i < NUWA_SCHED_DIAG_CPUS; ++i) {
        sum += lines[i].c[slot];
    }
    return sum;
}

/* ---------------- #8 UFS watchdog & OCS yield policy ---------------- */
enum nuwa_ufs_ocs_action {
    NUWA_UFS_OCS_READY   = 0u,
    NUWA_UFS_OCS_DEFER   = 1u,
    NUWA_UFS_OCS_TIMEOUT = 2u,
};

static inline int nuwa_ufs_wd_should_sleep_idle(uint32_t active_async_mask) {
    return (active_async_mask == 0u) ? 1 : 0;
}

static inline enum nuwa_ufs_ocs_action nuwa_ufs_ocs_probe_action(
    uint32_t ocs,
    uint32_t retries,
    uint32_t max_retries)
{
    if (ocs != 0x0fu) return NUWA_UFS_OCS_READY;
    if (retries < max_retries) return NUWA_UFS_OCS_DEFER;
    return NUWA_UFS_OCS_TIMEOUT;
}

/* ---------------- #9 Metal cache VFS negative-path fast-reject ---------------- */
static inline int nuwa_str_eq_c(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static inline int nuwa_str_eq_len_c(const char *a, size_t alen, const char *b) {
    if (!a || !b) return 0;
    size_t i = 0u;
    for (; i < alen; ++i) {
        if (b[i] == '\0' || a[i] != b[i]) return 0;
    }
    return (b[i] == '\0') ? 1 : 0;
}

static inline size_t nuwa_str_len_c(const char *s) {
    size_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') ++n;
    return n;
}

static inline int nuwa_str_ends_with_c(const char *s, size_t slen, const char *suf, size_t suflen) {
    if (!s || !suf || slen < suflen) return 0;
    for (size_t i = 0u; i < suflen; ++i) {
        if (s[slen - suflen + i] != suf[i]) return 0;
    }
    return 1;
}

static inline int nuwa_is_hex2_c(const char *s, size_t len) {
    if (!s || len != 2u) return 0;
    for (size_t i = 0u; i < 2u; ++i) {
        const char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return 0;
        }
    }
    return 1;
}

/* Lockless O(1) candidate check for vfs_vnode_in_metal_cache().
 * Directories always pass so rename/reclaim/mount semantics stay 100% exact.
 * Regular files skip NAME_CACHE_LOCK_SHARED() unless they match a cache artifact name. */
static inline int nuwa_vfs_metal_cache_candidate_name(
    const char *vname,
    int is_dir,
    const char *child_name,
    int child_len)
{
    if (is_dir) return 1;
    if (child_name && child_len > 0) {
        const size_t cl = (size_t)child_len;
        if (nuwa_str_eq_len_c(child_name, cl, "org.unixnu.metal") ||
            nuwa_str_eq_len_c(child_name, cl, "NativeAdrenoMetalV2-air-cache") ||
            nuwa_str_eq_len_c(child_name, cl, "air-v3")) {
            return 1;
        }
    }
    if (!vname || vname[0] == '\0') return 0;
    const size_t vl = nuwa_str_len_c(vname);
    if (nuwa_is_hex2_c(vname, vl)) return 1;
    if (nuwa_str_eq_c(vname, "org.unixnu.metal") ||
        nuwa_str_eq_c(vname, "NativeAdrenoMetalV2-air-cache") ||
        nuwa_str_eq_c(vname, "air-v3") ||
        nuwa_str_eq_c(vname, "pso-v1") ||
        nuwa_str_eq_c(vname, "pso-v2") ||
        nuwa_str_eq_c(vname, "nircache") ||
        nuwa_str_eq_c(vname, "com.nativeadreno.metal") ||
        nuwa_str_eq_c(vname, "modules.timestamp")) {
        return 1;
    }
    if (nuwa_str_ends_with_c(vname, vl, ".air", 4u) ||
        nuwa_str_ends_with_c(vname, vl, ".pso", 4u) ||
        nuwa_str_ends_with_c(vname, vl, ".mtlb", 5u) ||
        nuwa_str_ends_with_c(vname, vl, ".idx", 4u) ||
        nuwa_str_ends_with_c(vname, vl, ".data", 5u) ||
        nuwa_str_ends_with_c(vname, vl, ".lock", 5u) ||
        nuwa_str_ends_with_c(vname, vl, ".tmp", 4u) ||
        nuwa_str_ends_with_c(vname, vl, ".nmpso", 6u) ||
        nuwa_str_ends_with_c(vname, vl, ".nmir3", 6u) ||
        nuwa_str_ends_with_c(vname, vl, ".pcm", 4u) ||
        nuwa_str_ends_with_c(vname, vl, ".timestamp", 10u)) {
        return 1;
    }
    return 0;
}

#endif /* NUWA_WAVE10_POLICY_H */

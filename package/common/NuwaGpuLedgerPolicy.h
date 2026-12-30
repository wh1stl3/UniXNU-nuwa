/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Shared page-size-independent GPU memory ledger & wired-headroom policy (#32).
 * Included by both Adreno740 kernel code (via private staging copy) and host ASan+UBSan tests. */
#ifndef NUWA_GPU_LEDGER_POLICY_H
#define NUWA_GPU_LEDGER_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Matches XNU vm_memory_entry.h / IOMemoryDescriptor.h */
#define NUWA_GPU_LEDGER_TAG_GRAPHICS    4
#define NUWA_GPU_LEDGER_FLAG_FROM_KERN  (1u << 2)

#define NUWA_GPU_MAX_WIRED_PCT          68u
#define NUWA_GPU_FLOOR_MB_12G           512u
#define NUWA_GPU_POST_FLOOR_MB_12G      448u
#define NUWA_GPU_FLOOR_MB_8G            448u
#define NUWA_GPU_POST_FLOOR_MB_8G       384u
#define NUWA_GPU_RECLAIM_MIN_INTERVAL_MS 200u
#define NUWA_GPU_RECLAIM_AVAIL_THRESH_MB 1024u

static inline bool nuwa_gpu_reclaim_should_trigger(uint32_t enabled,
                                                   uint64_t now_ms,
                                                   uint64_t last_ms,
                                                   uint32_t min_interval_ms,
                                                   uint64_t avail_mb,
                                                   uint64_t threshold_mb) {
    if (enabled == 0u) return false;
    if (threshold_mb > 0ULL && avail_mb > threshold_mb) return false;
    if (last_ms > 0ULL && now_ms >= last_ms && (now_ms - last_ms) < (uint64_t)min_interval_ms) {
        return false;
    }
    return true;
}

static inline uint64_t nuwa_gpu_pages_to_mb(uint64_t pages, uint32_t page_shift) {
    if (page_shift >= 20u) {
        const uint32_t up = page_shift - 20u;
        if (up >= 64u) return UINT64_MAX;
        return pages > (UINT64_MAX >> up) ? UINT64_MAX : (pages << up);
    }
    const uint32_t down = 20u - page_shift;
    return pages >> down;
}

static inline uint64_t nuwa_gpu_bytes_to_mb_ceil(uint64_t bytes) {
    const uint64_t round = (1ULL << 20) - 1ULL;
    if (bytes > UINT64_MAX - round) return (UINT64_MAX >> 20) + 1ULL;
    return (bytes + round) >> 20;
}

static inline bool nuwa_gpu_ledger_params(uint32_t mode, int *out_tag, uint32_t *out_flags) {
    if (mode == 0u) return false;
    if (out_tag) *out_tag = NUWA_GPU_LEDGER_TAG_GRAPHICS;
    if (out_flags) *out_flags = NUWA_GPU_LEDGER_FLAG_FROM_KERN;
    return true;
}

static inline bool nuwa_gpu_wired_headroom_allow(uint32_t guard_en,
                                                 bool is_compositor,
                                                 uint64_t avail_mb,
                                                 uint64_t wired_mb,
                                                 uint64_t total_mb,
                                                 uint64_t req_bytes) {
    if (guard_en == 0u || is_compositor) return true;
    if (total_mb == 0ULL) return true;

    const bool is_12g_sku = (total_mb >= 7168ULL);
    const uint64_t floor_mb = is_12g_sku ? NUWA_GPU_FLOOR_MB_12G : NUWA_GPU_FLOOR_MB_8G;
    const uint64_t post_floor_mb = is_12g_sku ? NUWA_GPU_POST_FLOOR_MB_12G : NUWA_GPU_POST_FLOOR_MB_8G;
    const uint64_t req_mb = nuwa_gpu_bytes_to_mb_ceil(req_bytes);

    if (avail_mb < floor_mb) return false;
    if (req_mb > avail_mb || (avail_mb - req_mb) < post_floor_mb) return false;

    const uint64_t max_wired_mb = (total_mb / 100ULL) * NUWA_GPU_MAX_WIRED_PCT +
                                  ((total_mb % 100ULL) * NUWA_GPU_MAX_WIRED_PCT) / 100ULL;
    if (wired_mb > UINT64_MAX - req_mb) return false;
    if (wired_mb + req_mb > max_wired_mb) return false;
    return true;
}

/* Protected core daemon name check for 4 KiB DEVELOPMENT kernel Jetsam guard (#32). */
static inline bool nuwa_jetsam_is_protected_name(const char *name) {
    static const char *const kProtected[] = {
        "amfid",
        "backboardd",
        "SpringBoard",
        "WindowServer",
        "runningboardd",
        "trustd",
        "securityd",
        "containermanagerd",
        "lsd",
        "mediaserverd",
        "launchservicesd",
        "installd",
    };
    if (!name || name[0] == '\0') return false;
    for (unsigned i = 0; i < (unsigned)(sizeof(kProtected) / sizeof(kProtected[0])); ++i) {
        const char *a = name;
        const char *b = kProtected[i];
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (*a == '\0' && *b == '\0') return true;
    }
    return false;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_GPU_LEDGER_POLICY_H */

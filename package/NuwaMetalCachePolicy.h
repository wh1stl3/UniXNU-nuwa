/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 NativeMetal shared shader cache sandbox whitelist matcher.
 * Mirrors patches/xnu-11417/nuwa-metal-cache-access.patch so host ASan+UBSan
 * tests verify strict '/' boundary matching, hex2 shards, and clang PCM names. */
#ifndef NUWA_METAL_CACHE_POLICY_H
#define NUWA_METAL_CACHE_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define NUWA_METAL_SHARED_CACHE_ROOT "/private/var/mobile/Library/Caches/com.nativeadreno.metal"
#define NUWA_METAL_CACHES_ROOT       "/private/var/mobile/Library/Caches"

static inline bool
nuwa_mc_path_prefix_match(const char *path, const char *prefix, size_t plen)
{
    if (!path || !prefix) return false;
    return strncmp(path, prefix, plen) == 0 &&
           (path[plen] == '\0' || path[plen] == '/');
}

static inline bool
nuwa_mc_is_hex2(const char *s, size_t len)
{
    if (!s || len != 2u) return false;
    for (size_t i = 0u; i < 2u; ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

static inline bool
nuwa_mc_is_clang_pcm_name(const char *vn, size_t vlen)
{
    if (!vn || vlen == 0u) return false;
    return strcmp(vn, "modules.timestamp") == 0 ||
           (vlen >= 20u && strncmp(vn, "monolithic_metal.pcm", 20u) == 0) ||
           (vlen > 4u && strcmp(vn + vlen - 4u, ".pcm") == 0) ||
           (vlen > 8u && strcmp(vn + vlen - 8u, ".pcm.tmp") == 0) ||
           (vlen > 10u && strcmp(vn + vlen - 10u, ".timestamp") == 0) ||
           strstr(vn, ".pcm.lock") != NULL;
}

static inline bool
nuwa_mc_is_shared_cache_leaf(const char *vn, size_t vlen)
{
    if (!vn || vlen == 0u) return false;
    return nuwa_mc_is_hex2(vn, vlen) ||
           nuwa_mc_is_clang_pcm_name(vn, vlen) ||
           strcmp(vn, "com.nativeadreno.metal") == 0 ||
           strcmp(vn, "pso-v2") == 0 || strcmp(vn, "pso-v1") == 0 ||
           strcmp(vn, "air-v3") == 0 || strcmp(vn, "nircache") == 0 ||
           strcmp(vn, "NativeAdrenoMetalV2-msl-modules") == 0 ||
           strcmp(vn, "NativeAdrenoMetalV2-msl-cache") == 0 ||
           (vlen >= 9u && strncmp(vn, ".nm_probe", 9u) == 0) ||
           (vlen > 6u && strcmp(vn + vlen - 6u, ".nmpso") == 0) ||
           (vlen > 6u && strcmp(vn + vlen - 6u, ".nmir3") == 0) ||
           (vlen > 5u && strcmp(vn + vlen - 5u, ".data") == 0) ||
           (vlen > 5u && strcmp(vn + vlen - 5u, ".lock") == 0) ||
           (vlen > 4u && strcmp(vn + vlen - 4u, ".pso") == 0) ||
           (vlen > 4u && strcmp(vn + vlen - 4u, ".air") == 0) ||
           (vlen > 4u && strcmp(vn + vlen - 4u, ".tmp") == 0) ||
           (vlen > 4u && strcmp(vn + vlen - 4u, ".idx") == 0) ||
           (vlen > 5u && strcmp(vn + vlen - 5u, ".mtlb") == 0) ||
           strstr(vn, ".idx.lock") != NULL;
}

static inline bool
nuwa_mc_allow_path(const char *path, const char *parent_name, const char *child_name)
{
    if (!path || !path[0]) return false;
    const char *slash = strrchr(path, '/');
    const char *vn = slash ? (slash + 1) : path;
    size_t vlen = strlen(vn);
    if (child_name && strcmp(vn, "Caches") == 0 && strcmp(child_name, "com.nativeadreno.metal") == 0) {
        return strcmp(path, NUWA_METAL_CACHES_ROOT) == 0;
    }
    bool parent_is_msl_modules = (parent_name != NULL &&
        strcmp(parent_name, "NativeAdrenoMetalV2-msl-modules") == 0);
    if (!parent_is_msl_modules && !nuwa_mc_is_shared_cache_leaf(vn, vlen)) {
        return false;
    }
    return nuwa_mc_path_prefix_match(path, NUWA_METAL_SHARED_CACHE_ROOT,
                                     sizeof(NUWA_METAL_SHARED_CACHE_ROOT) - 1u);
}

#endif /* NUWA_METAL_CACHE_POLICY_H */

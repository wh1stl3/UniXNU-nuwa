// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for NativeMetal shared shader cache sandbox whitelist.
#include <assert.h>
#include <stdio.h>
#include "NuwaMetalCachePolicy.h"

int main(void) {
    /* Strict '/' boundary check */
    assert(nuwa_mc_path_prefix_match(NUWA_METAL_SHARED_CACHE_ROOT, NUWA_METAL_SHARED_CACHE_ROOT, 57u));
    assert(nuwa_mc_path_prefix_match(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/0a/foo.nmpso", NUWA_METAL_SHARED_CACHE_ROOT, 57u));
    assert(!nuwa_mc_path_prefix_match(NUWA_METAL_SHARED_CACHE_ROOT "_evil/pso-v2", NUWA_METAL_SHARED_CACHE_ROOT, 57u));
    assert(!nuwa_mc_path_prefix_match(NUWA_METAL_SHARED_CACHE_ROOT "2/air-v3", NUWA_METAL_SHARED_CACHE_ROOT, 57u));

    /* hex2 shard directories */
    assert(nuwa_mc_is_hex2("00", 2u));
    assert(nuwa_mc_is_hex2("ff", 2u));
    assert(nuwa_mc_is_hex2("A9", 2u));
    assert(!nuwa_mc_is_hex2("0", 1u));
    assert(!nuwa_mc_is_hex2("000", 3u));
    assert(!nuwa_mc_is_hex2("0g", 2u));

    /* Allowed leaves under shared root */
    assert(nuwa_mc_allow_path(NUWA_METAL_CACHES_ROOT, NULL, "com.nativeadreno.metal"));
    assert(!nuwa_mc_allow_path("/private/var/root/Library/Caches", NULL, "com.nativeadreno.metal"));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT, "Caches", NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v1", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/air-v3", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/nircache", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-cache", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/ab", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/ab/hash.nmpso", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/air-v3/cd/hash.nmir3", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/.nm_probe_123", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/hash.tmp", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules/monolithic_metal.pcm", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules/monolithic_metal.pcm.tmp", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules/monolithic_metal.pcm.lock-1234", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules/modules.timestamp", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/NativeAdrenoMetalV2-msl-modules/arbitrary_subdir", "NativeAdrenoMetalV2-msl-modules", NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/cache.idx.lock", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/pso-v2/cache.idx.lock-1234", NULL, NULL));
    assert(nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/air-v3/shader.mtlb", NULL, NULL));

    /* Rejected paths */
    assert(!nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "_evil/pso-v2/ab/hash.nmpso", NULL, NULL));
    assert(!nuwa_mc_allow_path("/private/var/mobile/Library/Preferences/foo.plist", NULL, NULL));
    assert(!nuwa_mc_allow_path(NUWA_METAL_SHARED_CACHE_ROOT "/evil.dylib", NULL, NULL));
    assert(!nuwa_mc_allow_path("/private/var/tmp/ab", NULL, NULL));

    printf("test_nuwa_metal_cache_policy_host: PASS\n");
    return 0;
}

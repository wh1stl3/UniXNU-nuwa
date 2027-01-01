/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host C regression test for #69: 16K low-global contiguous VA reservation & claim alignment. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaKmemMetaPolicy.h"

int main(void) {
    const uint64_t low_global_base = 0xfffffff000000000ULL;
    const uint64_t vr_mask_16k     = 0xFFFFFFFFFE000000ULL; /* 32 MiB L2 block mask */
    const uint64_t default_size    = 0x02000000ULL;         /* 32 MiB */

    /* Typical nuwa 16K layout: gVirtBase = 0xfffffff006000000 -> 96 MiB reservation, zero gap. */
    {
        const uint64_t gvirt = 0xfffffff006000000ULL;
        const uint64_t sz = nuwa_low_global_vr_size_16k(low_global_base, gvirt, vr_mask_16k, default_size);
        assert(sz == 0x06000000ULL);
        assert(low_global_base + sz == (gvirt & vr_mask_16k));
    }

    /* Unaligned gVirtBase values still align down cleanly with zero gap to aligned boundary. */
    {
        const uint64_t gvirts[] = {
            0xfffffff007004000ULL,
            0xfffffff008123400ULL,
            0xfffffff00a7fc000ULL,
        };
        for (size_t i = 0; i < sizeof(gvirts) / sizeof(gvirts[0]); ++i) {
            const uint64_t sz = nuwa_low_global_vr_size_16k(low_global_base, gvirts[i], vr_mask_16k, default_size);
            assert(low_global_base + sz == (gvirts[i] & vr_mask_16k));
            assert(sz >= default_size);
        }
    }

    /* Adjacent gVirtBase (exactly 32 MiB above low_global_base): 32 MiB, zero gap. */
    {
        const uint64_t gvirt = 0xfffffff002000000ULL;
        const uint64_t sz = nuwa_low_global_vr_size_16k(low_global_base, gvirt, vr_mask_16k, default_size);
        assert(sz == 0x02000000ULL);
        assert(low_global_base + sz == (gvirt & vr_mask_16k));
    }

    /* Degenerate / below-base gVirtBase falls back safely without underflow. */
    {
        assert(nuwa_low_global_vr_size_16k(low_global_base, low_global_base, vr_mask_16k, default_size) == default_size);
        assert(nuwa_low_global_vr_size_16k(low_global_base, 0xffffffeffe000000ULL, vr_mask_16k, default_size) == default_size);
    }

    /* kmem_range_init() placement assertion invariant. */
    assert(nuwa_kmem_claim_aligned(0xfffffff00301c000ULL, 0xfffffff00301c000ULL) == true);
    assert(nuwa_kmem_claim_aligned(0xfffffff00301c000ULL, 0xfffffff006000000ULL) == false);

    /* Ensure 16 GiB zone VA budget invariant remains intact. */
    assert(nuwa_kmem_zone_va_size(false) == (16ULL << 30));

    puts("test_nuwa_16k_va_gap_host: PASS");
    return 0;
}

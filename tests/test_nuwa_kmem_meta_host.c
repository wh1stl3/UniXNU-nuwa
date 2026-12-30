#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaKmemMetaPolicy.h"

int main(void) {
    const uint64_t page16k = 16384ULL;
    const uint64_t meta_sz = 24ULL;
    const uint64_t base = 0xfffffffb7c128000ULL;

    /* 16 KiB: chunks * 24 + 24 < 16384 when chunks <= 681 -> same page 0. */
    const uint64_t same_page_chunks[] = {1ULL, 100ULL, 680ULL, 681ULL};
    for (size_t i = 0; i < sizeof(same_page_chunks) / sizeof(same_page_chunks[0]); ++i) {
        const uint64_t right_meta = base + (same_page_chunks[i] + 1ULL) * meta_sz;
        assert(nuwa_kmem_meta_needs_populate(base, base, page16k, false) == true);
        assert(nuwa_kmem_meta_needs_populate(base, right_meta, page16k, true) == false);
    }

    /* chunks >= 682 -> right front crosses into page >= 1 -> must populate. */
    const uint64_t diff_page_chunks[] = {682ULL, 1024ULL, 2048ULL};
    for (size_t i = 0; i < sizeof(diff_page_chunks) / sizeof(diff_page_chunks[0]); ++i) {
        const uint64_t right_meta = base + (diff_page_chunks[i] + 1ULL) * meta_sz;
        assert(nuwa_kmem_meta_needs_populate(base, base, page16k, false) == true);
        assert(nuwa_kmem_meta_needs_populate(base, right_meta, page16k, true) == true);
    }

    /* Unaligned meta_min still compares trunc_page boundaries accurately. */
    assert(nuwa_kmem_meta_needs_populate(base + 0x200ULL, base + 0x3ff0ULL, page16k, true) == false);
    assert(nuwa_kmem_meta_needs_populate(base + 0x200ULL, base + 0x4000ULL, page16k, true) == true);

    /* ZONE_MAP_VA_SIZE policy: 16 GiB for non-ARM_LARGE_MEMORY, 128 GiB otherwise. */
    assert(nuwa_kmem_zone_va_size(false) == (16ULL << 30));
    assert(nuwa_kmem_zone_va_size(true) == (128ULL << 30));

    puts("test_nuwa_kmem_meta_host: PASS");
    return 0;
}

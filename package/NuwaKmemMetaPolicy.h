#ifndef NUWA_KMEM_META_POLICY_H
#define NUWA_KMEM_META_POLICY_H

#include <stdbool.h>
#include <stdint.h>

static inline uint64_t nuwa_kmem_trunc_page(uint64_t addr, uint64_t page_size) {
    return addr & ~(page_size - 1ULL);
}

/*
 * Returns true if kmem_init_meta_front() must populate the page backing
 * `meta_addr` into kernel_object. When from_right is true and the right front
 * lands on the same page as kmem_meta_range[i].min_address (already populated
 * by from_right == false), returning false avoids vm_resident.c:3044
 * double-insert panic (#58).
 */
static inline bool nuwa_kmem_meta_needs_populate(uint64_t meta_min,
                                                 uint64_t meta_addr,
                                                 uint64_t page_size,
                                                 bool from_right) {
    if (page_size == 0ULL || (page_size & (page_size - 1ULL)) != 0ULL) {
        return true;
    }
    if (!from_right) {
        return true;
    }
    return nuwa_kmem_trunc_page(meta_addr, page_size) !=
           nuwa_kmem_trunc_page(meta_min, page_size);
}

/*
 * Small non-ARM_LARGE_MEMORY kernel VA layout (both 4 KiB and 16 KiB) reserves
 * 16 GiB for ZONE_MAP_VA_SIZE so kmem_ranges have +8 GiB headroom alongside the
 * 10+ GiB physmap.
 */
static inline uint64_t nuwa_kmem_zone_va_size(bool is_large_memory) {
    return is_large_memory ? (128ULL << 30) : (16ULL << 30);
}

/*
 * 16 KiB BCM2837/nuwa region_select == 2 low-global VA reservation size (#69).
 * Extends the reservation from low_global_base up to (gvirt_base & vr_mask) so
 * there is zero unreserved VA gap between LOW_GLOBAL_BASE_ADDRESS and gVirtBase.
 */
static inline uint64_t nuwa_low_global_vr_size_16k(uint64_t low_global_base,
                                                   uint64_t gvirt_base,
                                                   uint64_t vr_mask,
                                                   uint64_t default_size) {
    const uint64_t gvirt_aligned = gvirt_base & vr_mask;
    return (gvirt_aligned > low_global_base)
               ? (gvirt_aligned - low_global_base)
               : default_size;
}

/*
 * kmem_range_init() diagnostic invariant (#69): actual vm_map_find_space()
 * placement must match the planned claim min_address.
 */
static inline bool nuwa_kmem_claim_aligned(uint64_t planned_min,
                                           uint64_t actual_vme_start) {
    return actual_vme_start == planned_min;
}

#endif /* NUWA_KMEM_META_POLICY_H */

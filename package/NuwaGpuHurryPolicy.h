/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 policy helper for display-side < 2 ms GPU-late Hurry-Speed (#60 M4).
 * If >= 3 of the last 32 frames missed a 120 Hz vsync (dt in 12..25 ms) with
 * GPU fence wait completing < 2 ms past the missed vsync, hold GPU top OPP for 5 s. */
#ifndef NUWA_GPU_HURRY_POLICY_H
#define NUWA_GPU_HURRY_POLICY_H

#include <stdint.h>

#define NUWA_GPU_HURRY_MIN_MISS_DT_NS   12000000ull
#define NUWA_GPU_HURRY_MAX_MISS_DT_NS   25000000ull
#define NUWA_GPU_HURRY_MAX_LATE_NS      2000000ull
#define NUWA_GPU_HURRY_HOLD_NS          5000000000ull
#define NUWA_GPU_HURRY_THRESHOLD        3u

typedef struct {
    uint32_t late_mask;
    uint32_t triggers;
    uint64_t until_ns;
} NuwaGpuHurryState;

static inline unsigned nuwa_gpu_hurry_popcount32(uint32_t v)
{
    unsigned c = 0u;
    while (v) {
        v &= (v - 1u);
        ++c;
    }
    return c;
}

static inline int nuwa_gpu_hurry_observe(
    NuwaGpuHurryState *st,
    uint64_t frame_dt_ns,
    uint64_t gpu_fence_late_ns,
    uint64_t now_ns,
    int enabled)
{
    if (!st || !enabled) {
        return 0;
    }
    const uint32_t hit = (frame_dt_ns >= NUWA_GPU_HURRY_MIN_MISS_DT_NS &&
                          frame_dt_ns <= NUWA_GPU_HURRY_MAX_MISS_DT_NS &&
                          gpu_fence_late_ns > 0ull &&
                          gpu_fence_late_ns < NUWA_GPU_HURRY_MAX_LATE_NS) ? 1u : 0u;
    st->late_mask = (st->late_mask << 1) | hit;
    if (hit && nuwa_gpu_hurry_popcount32(st->late_mask) >= NUWA_GPU_HURRY_THRESHOLD) {
        st->until_ns = now_ns + NUWA_GPU_HURRY_HOLD_NS;
        st->triggers++;
        return 1;
    }
    return 0;
}

static inline int nuwa_gpu_hurry_is_active(
    const NuwaGpuHurryState *st,
    uint64_t now_ns,
    uint32_t thermal_level,
    int enabled)
{
    if (!st || !enabled || thermal_level >= 2u) {
        return 0;
    }
    return (st->until_ns != 0ull && now_ns < st->until_ns) ? 1 : 0;
}

#endif /* NUWA_GPU_HURRY_POLICY_H */

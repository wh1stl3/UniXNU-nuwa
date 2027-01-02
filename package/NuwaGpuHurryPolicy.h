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
#define NUWA_GPU_HURRY_IDLE_RESET_NS    100000000ull
#define NUWA_GPU_HURRY_THRESHOLD        3u
#define NUWA_GPU_HURRY_RING_CAP         64u

struct nuwa_gpu_hurry_frame {
    uint64_t frame_id;
    uint64_t target_vblank_ns;
    uint64_t fence_done_ns; /* 0 when frame had no GPU fence wait */
    uint64_t retire_ts_ns;
};

struct nuwa_gpu_hurry_ring {
    struct nuwa_gpu_hurry_frame slots[NUWA_GPU_HURRY_RING_CAP];
    uint32_t wr;
    uint32_t rd;
};

typedef struct {
    uint32_t late_mask;
    uint32_t triggers;
    uint64_t until_ns;
    uint64_t last_frame_id;
    uint64_t last_retire_ns;
    uint32_t observed;
    uint32_t hits;
    uint32_t gaps;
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

static inline void nuwa_gpu_hurry_reset(NuwaGpuHurryState *st)
{
    if (!st) return;
    st->late_mask = 0u;
    st->until_ns = 0ull;
    st->last_frame_id = 0ull;
    st->last_retire_ns = 0ull;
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
    st->observed++;
    const uint32_t hit = (frame_dt_ns >= NUWA_GPU_HURRY_MIN_MISS_DT_NS &&
                          frame_dt_ns <= NUWA_GPU_HURRY_MAX_MISS_DT_NS &&
                          gpu_fence_late_ns > 0ull &&
                          gpu_fence_late_ns < NUWA_GPU_HURRY_MAX_LATE_NS) ? 1u : 0u;
    if (hit) st->hits++;
    st->late_mask = (st->late_mask << 1) | hit;
    if (hit && nuwa_gpu_hurry_popcount32(st->late_mask) >= NUWA_GPU_HURRY_THRESHOLD) {
        st->until_ns = now_ns + NUWA_GPU_HURRY_HOLD_NS;
        st->triggers++;
        return 1;
    }
    return 0;
}

/* Per-frame, same-frame fence attribution. Normal frames ALWAYS shift 0 into late_mask.
 * Sequence gaps, clock regression, or idle >= 100 ms clear stale history. */
static inline int nuwa_gpu_hurry_observe_frame(
    NuwaGpuHurryState *st,
    const struct nuwa_gpu_hurry_frame *f,
    int enabled)
{
    if (!st || !f || !enabled || f->frame_id == 0ull || f->retire_ts_ns == 0ull) {
        return 0;
    }
    if (st->last_frame_id != 0ull &&
        (f->frame_id != st->last_frame_id + 1ull ||
         f->retire_ts_ns < st->last_retire_ns ||
         (f->retire_ts_ns - st->last_retire_ns) >= NUWA_GPU_HURRY_IDLE_RESET_NS)) {
        st->late_mask = 0u;
        st->gaps++;
        st->last_frame_id = f->frame_id;
        st->last_retire_ns = f->retire_ts_ns;
        return 0;
    }
    const uint64_t frame_dt_ns = (st->last_retire_ns != 0ull && f->retire_ts_ns > st->last_retire_ns)
        ? (f->retire_ts_ns - st->last_retire_ns)
        : 0ull;
    const uint64_t late_ns = (f->fence_done_ns > 0ull && f->target_vblank_ns > 0ull &&
                              f->fence_done_ns > f->target_vblank_ns)
        ? (f->fence_done_ns - f->target_vblank_ns)
        : 0ull;
    st->last_frame_id = f->frame_id;
    st->last_retire_ns = f->retire_ts_ns;
    return nuwa_gpu_hurry_observe(st, frame_dt_ns, late_ns, f->retire_ts_ns, enabled);
}

static inline int nuwa_gpu_hurry_is_active_ex(
    const NuwaGpuHurryState *st,
    uint64_t now_ns,
    uint32_t thermal_level,
    int enabled,
    int interactive_active)
{
    if (!st || !enabled || thermal_level >= 2u || !interactive_active) {
        return 0;
    }
    return (st->until_ns != 0ull && now_ns < st->until_ns) ? 1 : 0;
}

static inline int nuwa_gpu_hurry_is_active(
    const NuwaGpuHurryState *st,
    uint64_t now_ns,
    uint32_t thermal_level,
    int enabled)
{
    return nuwa_gpu_hurry_is_active_ex(st, now_ns, thermal_level, enabled, 1);
}

#endif /* NUWA_GPU_HURRY_POLICY_H */

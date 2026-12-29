/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * SM8550 safe screen-off rest arbitration & 250ms common-beat helper (nuwa).
 * Adapted conceptually from iola1999 annibale_rest.c (soft arbitration only;
 * no apps RSC SLEEP/WAKE TCS, no SS3, no MC0/SH0 BCM_GONE, no cx.lvl=0). */
#ifndef NUWA_REST_POLICY_H
#define NUWA_REST_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_REST_BEAT_MS 250u

enum NuwaBusyKind {
    NUWA_BUSY_DISPLAY = 0,
    NUWA_BUSY_GPU     = 1,
    NUWA_BUSY_VPU     = 2,
    NUWA_BUSY_CAM     = 3,
    NUWA_BUSY_WIFI    = 4,
    NUWA_BUSY_BT      = 5,
    NUWA_BUSY_AUDIO   = 6,
    NUWA_BUSY_USB     = 7,
    NUWA_BUSY_UFS     = 8,
    NUWA_BUSY_SENSORS = 9,
    NUWA_BUSY_COUNT   = 10
};

struct nuwa_rest_state {
    uint32_t busy_mask;
    uint32_t busy_kept[NUWA_BUSY_COUNT];
    uint32_t beat_snaps;
};

static inline uint32_t nuwa_rest_deadline_ms(uint32_t ms, uint32_t off_ms, int display_on) {
    if (display_on || ms == 0u) return ms;
    uint32_t target = (off_ms > ms) ? off_ms : ms;
    const uint32_t rem = target % NUWA_REST_BEAT_MS;
    if (rem != 0u) target += (NUWA_REST_BEAT_MS - rem);
    return target;
}

static inline void nuwa_rest_set_busy(struct nuwa_rest_state *st, enum NuwaBusyKind kind, int busy) {
    if (!st || (unsigned)kind >= NUWA_BUSY_COUNT) return;
    const uint32_t bit = 1u << (unsigned)kind;
    if (busy) {
        __atomic_fetch_or(&st->busy_mask, bit, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(&st->busy_mask, ~bit, __ATOMIC_RELEASE);
    }
}

static inline uint32_t nuwa_rest_sample_busy(struct nuwa_rest_state *st) {
    if (!st) return 0u;
    const uint32_t m = __atomic_load_n(&st->busy_mask, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < NUWA_BUSY_COUNT; ++i) {
        if (m & (1u << i)) ++st->busy_kept[i];
    }
    return m;
}

static inline unsigned nuwa_rest_top_keeper(const struct nuwa_rest_state *st, uint32_t *count_out) {
    unsigned top = 0u;
    uint32_t best = 0u;
    if (st) {
        for (unsigned i = 0; i < NUWA_BUSY_COUNT; ++i) {
            if (st->busy_kept[i] > best) {
                best = st->busy_kept[i];
                top = i;
            }
        }
    }
    if (count_out) *count_out = best;
    return top;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_REST_POLICY_H */

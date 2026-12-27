// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure button debounce and bounce-guard state machine for nuwa PMIC buttons.
#ifndef NUWA_BUTTON_CORE_H
#define NUWA_BUTTON_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_BTN_DEBOUNCE_VOLUP_NS 32000000ULL /* DTBO debounce-interval = 0x20 (32 ms) */
#define NUWA_BTN_BOUNCE_GUARD_NS   40000000ULL /* 40 ms release bounce guard for missed clicks */

struct nuwa_btn_debounce {
    uint32_t stable_mask;
    uint32_t pending_volup;
    uint32_t pending_volup_val;
    uint64_t pending_deadline_ns;
    uint32_t debounced_glitches;
    uint32_t missed_clicks;
    uint64_t last_release_ns[4];
};

static inline void nuwa_btn_debounce_init(struct nuwa_btn_debounce *st, uint32_t initial_mask) {
    if (!st) return;
    st->stable_mask = initial_mask;
    st->pending_volup = 0u;
    st->pending_volup_val = 0u;
    st->pending_deadline_ns = 0u;
    st->debounced_glitches = 0u;
    st->missed_clicks = 0u;
    for (unsigned i = 0; i < 4u; ++i) st->last_release_ns[i] = 0u;
}

/* Advance debounce state for bit `volup_bit`. PON keys (pwrkey/resin) pass through immediately.
 * Returns the effective stable mask; sets *wait_ns_out to remaining debounce ns (0 if idle). */
static inline uint32_t nuwa_btn_debounce_step(struct nuwa_btn_debounce *st, uint32_t raw_mask,
                                              uint32_t volup_bit, uint64_t now_ns,
                                              uint64_t *wait_ns_out) {
    uint64_t wait_ns = 0u;
    if (!st) {
        if (wait_ns_out) *wait_ns_out = 0u;
        return raw_mask;
    }
    const uint32_t raw_up = (raw_mask & volup_bit) ? 1u : 0u;
    const uint32_t stable_up = (st->stable_mask & volup_bit) ? 1u : 0u;
    uint32_t next_mask = (raw_mask & ~volup_bit) | (stable_up ? volup_bit : 0u);

    if (raw_up == stable_up) {
        if (st->pending_volup) {
            st->pending_volup = 0u;
            st->pending_deadline_ns = 0u;
            ++st->debounced_glitches;
        }
    } else if (!st->pending_volup || st->pending_volup_val != raw_up) {
        st->pending_volup = 1u;
        st->pending_volup_val = raw_up;
        st->pending_deadline_ns = now_ns + NUWA_BTN_DEBOUNCE_VOLUP_NS;
        wait_ns = NUWA_BTN_DEBOUNCE_VOLUP_NS;
    } else if (now_ns >= st->pending_deadline_ns) {
        st->pending_volup = 0u;
        st->pending_deadline_ns = 0u;
        next_mask = (raw_mask & ~volup_bit) | (raw_up ? volup_bit : 0u);
    } else {
        wait_ns = st->pending_deadline_ns - now_ns;
    }
    st->stable_mask = next_mask;
    if (wait_ns_out) *wait_ns_out = wait_ns;
    return next_mask;
}

static inline uint32_t nuwa_btn_filter_missed(struct nuwa_btn_debounce *st, uint32_t edges,
                                              uint32_t mask, uint32_t last_mask, uint64_t now_ns) {
    uint32_t missed = edges & ~mask & ~last_mask;
    if (!st) return missed;
    for (unsigned bit = 1u; bit < 4u; ++bit) {
        const uint32_t b = 1u << bit;
        if ((missed & b) && st->last_release_ns[bit] &&
            now_ns >= st->last_release_ns[bit] &&
            (now_ns - st->last_release_ns[bit] < NUWA_BTN_BOUNCE_GUARD_NS)) {
            missed &= ~b;
        }
    }
    if (missed) st->missed_clicks += (uint32_t)__builtin_popcount(missed);
    return missed;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_BUTTON_CORE_H */

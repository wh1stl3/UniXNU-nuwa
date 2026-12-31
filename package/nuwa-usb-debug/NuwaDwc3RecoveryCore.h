/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Pure C11 two-level DWC3 enumeration stall recovery state machine (#34).
 * Adapted from enuma's EnumaDwc3RecoveryCore.h for SM8550 (nuwa).
 * Prevents host enumeration hangs without triggering false resets during
 * normal configured idle, USB suspend, or VBUS unplugged states.
 *
 * Host-tested with ASan+UBSan (tests/test_nuwa_dwc3_recovery_host.c).
 */
#ifndef NUWA_DWC3_RECOVERY_CORE_H
#define NUWA_DWC3_RECOVERY_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_DWC3_REC_STALL_NS    3000000000ULL /* 3 s unconfigured stall */
#define NUWA_DWC3_REC_COOLDOWN_NS 5000000000ULL /* 5 s min interval between retries */
#define NUWA_DWC3_REC_MAX_L1      2u
#define NUWA_DWC3_REC_MAX_L2      2u

enum nuwa_dwc3_rec_action {
    NUWA_DWC3_REC_NONE           = 0,
    NUWA_DWC3_REC_L1_SOFT_RECONN = 1,
    NUWA_DWC3_REC_L2_REINIT_CTRL = 2,
};

struct nuwa_dwc3_recovery_state {
    uint64_t last_progress_ns;
    uint64_t last_recovery_ns;
    uint32_t last_events;
    uint32_t last_bus_resets;
    uint32_t l1_attempts;
    uint32_t l2_attempts;
    uint32_t l1_total;
    uint32_t l2_total;
    uint32_t recoveries_ok;
    bool was_unconfigured_stalled;
    bool exhausted;
};

static inline void nuwa_dwc3_recovery_init(struct nuwa_dwc3_recovery_state *st,
                                           uint64_t now_ns)
{
    if (!st) return;
    st->last_progress_ns = now_ns;
    st->last_recovery_ns = 0ULL;
    st->last_events = 0u;
    st->last_bus_resets = 0u;
    st->l1_attempts = 0u;
    st->l2_attempts = 0u;
    st->l1_total = 0u;
    st->l2_total = 0u;
    st->recoveries_ok = 0u;
    st->was_unconfigured_stalled = false;
    st->exhausted = false;
}

static inline enum nuwa_dwc3_rec_action
nuwa_dwc3_recovery_eval(struct nuwa_dwc3_recovery_state *st,
                        uint64_t now_ns,
                        bool vbus_present,
                        bool configured,
                        bool in_suspend,
                        uint32_t ep0_state,
                        uint32_t events_total,
                        uint32_t bus_resets)
{
    if (!st) return NUWA_DWC3_REC_NONE;

    /* Never reset while cable is unplugged or host suspended. */
    if (!vbus_present || in_suspend) {
        st->last_progress_ns = now_ns;
        st->l1_attempts = 0u;
        st->l2_attempts = 0u;
        st->exhausted = false;
        st->was_unconfigured_stalled = false;
        st->last_events = events_total;
        st->last_bus_resets = bus_resets;
        return NUWA_DWC3_REC_NONE;
    }

    /* Normal configured idle: reset retry budget and record recovery success. */
    if (configured) {
        if (st->was_unconfigured_stalled) {
            st->recoveries_ok++;
            st->was_unconfigured_stalled = false;
        }
        st->last_progress_ns = now_ns;
        st->l1_attempts = 0u;
        st->l2_attempts = 0u;
        st->exhausted = false;
        st->last_events = events_total;
        st->last_bus_resets = bus_resets;
        return NUWA_DWC3_REC_NONE;
    }

    /* Track forward progress (new non-reset events reset stall timer). */
    const bool new_reset = (bus_resets != st->last_bus_resets);
    const bool new_evt = (events_total != st->last_events);
    st->last_bus_resets = bus_resets;
    st->last_events = events_total;
    if (new_evt && !new_reset && ep0_state <= 1u) {
        st->last_progress_ns = now_ns;
    }

    if (st->exhausted) return NUWA_DWC3_REC_NONE;

    /* Only consider stalled if we actually saw enumeration activity (reset or EP0 active). */
    const bool active_enum = (bus_resets > 0u) || (ep0_state > 1u);
    if (!active_enum) {
        st->last_progress_ns = now_ns;
        return NUWA_DWC3_REC_NONE;
    }

    const uint64_t stall_elapsed = (now_ns > st->last_progress_ns) ? (now_ns - st->last_progress_ns) : 0ULL;
    if (stall_elapsed < NUWA_DWC3_REC_STALL_NS) {
        return NUWA_DWC3_REC_NONE;
    }

    if (st->last_recovery_ns != 0ULL &&
        (now_ns <= st->last_recovery_ns || (now_ns - st->last_recovery_ns) < NUWA_DWC3_REC_COOLDOWN_NS)) {
        return NUWA_DWC3_REC_NONE;
    }

    st->was_unconfigured_stalled = true;
    st->last_recovery_ns = now_ns;
    st->last_progress_ns = now_ns;

    if (st->l1_attempts < NUWA_DWC3_REC_MAX_L1) {
        st->l1_attempts++;
        st->l1_total++;
        return NUWA_DWC3_REC_L1_SOFT_RECONN;
    }
    if (st->l2_attempts < NUWA_DWC3_REC_MAX_L2) {
        st->l2_attempts++;
        st->l2_total++;
        return NUWA_DWC3_REC_L2_REINIT_CTRL;
    }
    st->exhausted = true;
    return NUWA_DWC3_REC_NONE;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_DWC3_RECOVERY_CORE_H */

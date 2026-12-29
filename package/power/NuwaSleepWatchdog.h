/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C wake-stuck watchdog health guard for ShengSleep (#54).
 * During normal idle sleep, boot_reset_watchdog_ping() keeps the 30 s Gunyah WDT alive.
 * If a display wake or power transition stalls longer than timeout_ns, stop pinging so
 * the hardware watchdog recovers the device to fastboot instead of hanging forever. */
#ifndef NUWA_SLEEP_WATCHDOG_H
#define NUWA_SLEEP_WATCHDOG_H

#include <stdint.h>

#define NUWA_SLEEP_WAKE_STUCK_NS (15000000000ULL) /* 15 s */

typedef struct {
    uint64_t wake_pending_since_ns;
    uint64_t transition_since_ns;
} NuwaSleepWdgState;

static inline void nuwa_sleep_wdg_init(NuwaSleepWdgState *s) {
    if (!s) return;
    s->wake_pending_since_ns = 0ULL;
    s->transition_since_ns = 0ULL;
}

static inline void nuwa_sleep_wdg_note_wake_req(NuwaSleepWdgState *s, uint64_t now_ns) {
    if (!s) return;
    if (s->wake_pending_since_ns == 0ULL) {
        s->wake_pending_since_ns = now_ns ? now_ns : 1ULL;
    }
}

static inline void nuwa_sleep_wdg_clear_wake(NuwaSleepWdgState *s) {
    if (!s) return;
    s->wake_pending_since_ns = 0ULL;
}

static inline void nuwa_sleep_wdg_note_transition(NuwaSleepWdgState *s, uint64_t now_ns) {
    if (!s) return;
    s->transition_since_ns = now_ns ? now_ns : 1ULL;
}

static inline void nuwa_sleep_wdg_clear_transition(NuwaSleepWdgState *s) {
    if (!s) return;
    s->transition_since_ns = 0ULL;
}

static inline int nuwa_sleep_wdg_should_ping(const NuwaSleepWdgState *s, uint64_t now_ns, uint64_t timeout_ns) {
    if (!s) return 1;
    const uint64_t limit = timeout_ns ? timeout_ns : NUWA_SLEEP_WAKE_STUCK_NS;
    if (s->wake_pending_since_ns != 0ULL && now_ns > s->wake_pending_since_ns &&
        (now_ns - s->wake_pending_since_ns) >= limit) {
        return 0;
    }
    if (s->transition_since_ns != 0ULL && now_ns > s->transition_since_ns &&
        (now_ns - s->transition_since_ns) >= limit) {
        return 0;
    }
    return 1;
}

#endif /* NUWA_SLEEP_WATCHDOG_H */

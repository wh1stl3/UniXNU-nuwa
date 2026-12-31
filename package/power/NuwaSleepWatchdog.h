/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C lock-free atomic wake-stuck watchdog health guard for ShengSleep & BootReset (#54).
 * During normal idle sleep, boot_reset_watchdog_ping() keeps the 30 s Gunyah WDT alive.
 * If a display wake or power transition stalls longer than timeout_ns, both wdt_thread
 * and ShengSleep::tick() stop pinging so the hardware watchdog recovers the device to fastboot. */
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
    __atomic_store_n(&s->wake_pending_since_ns, 0ULL, __ATOMIC_RELEASE);
    __atomic_store_n(&s->transition_since_ns, 0ULL, __ATOMIC_RELEASE);
}

static inline void nuwa_sleep_wdg_note_wake_req(NuwaSleepWdgState *s, uint64_t now_ns) {
    if (!s) return;
    const uint64_t stamp = now_ns ? now_ns : 1ULL;
    uint64_t expected = 0ULL;
    (void)__atomic_compare_exchange_n(&s->wake_pending_since_ns, &expected, stamp,
                                      0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static inline void nuwa_sleep_wdg_clear_wake(NuwaSleepWdgState *s) {
    if (!s) return;
    __atomic_store_n(&s->wake_pending_since_ns, 0ULL, __ATOMIC_RELEASE);
}

static inline void nuwa_sleep_wdg_note_transition(NuwaSleepWdgState *s, uint64_t now_ns) {
    if (!s) return;
    __atomic_store_n(&s->transition_since_ns, now_ns ? now_ns : 1ULL, __ATOMIC_RELEASE);
}

static inline void nuwa_sleep_wdg_clear_transition(NuwaSleepWdgState *s) {
    if (!s) return;
    __atomic_store_n(&s->transition_since_ns, 0ULL, __ATOMIC_RELEASE);
}

static inline int nuwa_sleep_wdg_should_ping(const NuwaSleepWdgState *s, uint64_t now_ns, uint64_t timeout_ns) {
    if (!s) return 1;
    const uint64_t limit = timeout_ns ? timeout_ns : NUWA_SLEEP_WAKE_STUCK_NS;
    const uint64_t wake_since = __atomic_load_n(&s->wake_pending_since_ns, __ATOMIC_ACQUIRE);
    if (wake_since != 0ULL && now_ns > wake_since && (now_ns - wake_since) >= limit) {
        return 0;
    }
    const uint64_t trans_since = __atomic_load_n(&s->transition_since_ns, __ATOMIC_ACQUIRE);
    if (trans_since != 0ULL && now_ns > trans_since && (now_ns - trans_since) >= limit) {
        return 0;
    }
    return 1;
}

/* Poll sleep interval for NuwaUsbDebug main loop (#28): never sleep 150 ms while an
 * injected button/touch gesture (e.g. 100 ms key power) is still pending release. */
static inline uint32_t nuwa_usb_poll_sleep_ms(uint32_t cfg_dtr, uint32_t inject_active, uint32_t panel_sleeping) {
    if (cfg_dtr || inject_active) return 4u;
    return panel_sleeping ? 150u : 20u;
}

#endif /* NUWA_SLEEP_WATCHDOG_H */

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Pure C11 IRQ / storm-guard / wakeup policy for SM8550 DWC3 Event Buffer 0
 * (GICv3 SPI 0x85, INTID 165).
 *
 * Host-tested with ASan+UBSan (tests/test_nuwa_dwc3_irq_host.c).
 */
#ifndef NUWA_DWC3_IRQ_CORE_H
#define NUWA_DWC3_IRQ_CORE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_DWC3_IRQ_STORM_WINDOW_NS  100000000ULL /* 100 ms sliding window */
#define NUWA_DWC3_IRQ_STORM_MAX_EMPTY  64u          /* empty IRQs in window -> trip fallback */
#define NUWA_DWC3_IDLE_WAIT_MS         120u         /* hotplug/recovery check cadence when IRQ armed */
#define NUWA_DWC3_SLEEP_WAIT_MS        5000u        /* panel-sleeping cadence when IRQ armed */
#define NUWA_DWC3_ACTIVE_INJECT_MS     4u           /* active tap/swipe interpolation cadence */

struct nuwa_dwc3_irq_state {
    uint64_t window_start_ns;
    uint32_t empty_in_window;
    uint32_t total_irqs;
    uint32_t empty_irqs;
    uint32_t storm_trips;
    bool armed;
    bool fallback_poll;
};

static inline void nuwa_dwc3_irq_init(struct nuwa_dwc3_irq_state *st, bool enable_irq)
{
    if (!st) return;
    st->window_start_ns = 0ULL;
    st->empty_in_window = 0u;
    st->total_irqs = 0u;
    st->empty_irqs = 0u;
    st->storm_trips = 0u;
    st->armed = enable_irq;
    st->fallback_poll = !enable_irq;
}

/* Called from ISR after masking GEVNTSIZ[31]. Returns true if thread should be woken. */
static inline bool nuwa_dwc3_irq_on_fire(struct nuwa_dwc3_irq_state *st,
                                         bool has_events,
                                         uint64_t now_ns)
{
    if (!st) return false;
    st->total_irqs++;
    if (has_events) {
        st->empty_in_window = 0u;
        return true;
    }
    st->empty_irqs++;
    if (st->window_start_ns == 0ULL || now_ns < st->window_start_ns ||
        (now_ns - st->window_start_ns) >= NUWA_DWC3_IRQ_STORM_WINDOW_NS) {
        st->window_start_ns = now_ns;
        st->empty_in_window = 1u;
        return false;
    }
    st->empty_in_window++;
    if (st->empty_in_window >= NUWA_DWC3_IRQ_STORM_MAX_EMPTY) {
        st->armed = false;
        st->fallback_poll = true;
        st->storm_trips++;
        return true; /* wake thread to switch cleanly to polling */
    }
    return false;
}

/* True if worker thread may re-arm GEVNTSIZ[31]=0 after draining events. */
static inline bool nuwa_dwc3_irq_should_rearm(const struct nuwa_dwc3_irq_state *st)
{
    return st && st->armed && !st->fallback_poll;
}

/* Compute next wait timeout (ms) for usbDebugThread. */
static inline uint32_t nuwa_dwc3_wait_timeout_ms(bool irq_mode,
                                                 bool configured_dtr,
                                                 bool inject_active,
                                                 bool panel_sleeping,
                                                 bool has_pending_work,
                                                 uint32_t poll_fallback_ms)
{
    if (has_pending_work) return 0u;
    if (inject_active) return NUWA_DWC3_ACTIVE_INJECT_MS;
    if (!irq_mode) return poll_fallback_ms;
    if (panel_sleeping) return NUWA_DWC3_SLEEP_WAIT_MS;
    (void)configured_dtr;
    return NUWA_DWC3_IDLE_WAIT_MS;
}

/* Guard against lost wakeups: skip thread_block if wake sequence changed or work appeared. */
static inline bool nuwa_dwc3_should_skip_block(uint32_t seen_seq,
                                               uint32_t cur_seq,
                                               bool has_pending_work)
{
    return (seen_seq != cur_seq) || has_pending_work;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_DWC3_IRQ_CORE_H */

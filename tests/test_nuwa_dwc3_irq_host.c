/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include "../package/nuwa-usb-debug/NuwaDwc3IrqCore.h"

int main(void)
{
    struct nuwa_dwc3_irq_state st;
    nuwa_dwc3_irq_init(&st, true);
    assert(nuwa_dwc3_irq_should_rearm(&st));
    assert(st.total_irqs == 0u);
    assert(st.storm_trips == 0u);

    /* Real event wakes thread and resets empty streak. */
    assert(nuwa_dwc3_irq_on_fire(&st, false, 1000000ULL) == false);
    assert(st.empty_in_window == 1u);
    assert(nuwa_dwc3_irq_on_fire(&st, true, 2000000ULL) == true);
    assert(st.empty_in_window == 0u);
    assert(nuwa_dwc3_irq_should_rearm(&st));

    /* Sliding window reset avoids false storm trip. */
    for (uint32_t i = 0; i < NUWA_DWC3_IRQ_STORM_MAX_EMPTY - 1u; ++i) {
        assert(nuwa_dwc3_irq_on_fire(&st, false, 10000000ULL + (uint64_t)i * 1000ULL) == false);
    }
    assert(nuwa_dwc3_irq_should_rearm(&st));
    assert(nuwa_dwc3_irq_on_fire(&st, false, 200000000ULL) == false);
    assert(st.empty_in_window == 1u);
    assert(st.storm_trips == 0u);

    /* Storm inside single window trips fallback cleanly. */
    for (uint32_t i = 1; i < NUWA_DWC3_IRQ_STORM_MAX_EMPTY; ++i) {
        const bool wake = nuwa_dwc3_irq_on_fire(&st, false, 200000000ULL + (uint64_t)i * 1000ULL);
        if (i + 1u == NUWA_DWC3_IRQ_STORM_MAX_EMPTY) {
            assert(wake == true);
        } else {
            assert(wake == false);
        }
    }
    assert(!nuwa_dwc3_irq_should_rearm(&st));
    assert(st.fallback_poll == true);
    assert(st.storm_trips == 1u);

    /* Wait timeout policy. */
    assert(nuwa_dwc3_wait_timeout_ms(true, true, false, false, true, 8u) == 0u);
    assert(nuwa_dwc3_wait_timeout_ms(true, true, true, false, false, 8u) == NUWA_DWC3_ACTIVE_INJECT_MS);
    assert(nuwa_dwc3_wait_timeout_ms(true, true, false, true, false, 8u) == NUWA_DWC3_SLEEP_WAIT_MS);
    assert(nuwa_dwc3_wait_timeout_ms(true, true, false, false, false, 8u) == NUWA_DWC3_IDLE_WAIT_MS);
    assert(nuwa_dwc3_wait_timeout_ms(false, true, false, false, false, 8u) == 8u);

    /* Lost wakeup guard. */
    assert(nuwa_dwc3_should_skip_block(1u, 1u, false) == false);
    assert(nuwa_dwc3_should_skip_block(1u, 2u, false) == true);
    assert(nuwa_dwc3_should_skip_block(1u, 1u, true) == true);

    return 0;
}

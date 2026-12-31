/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for #28 wake-stuck watchdog & USB poll sleep guard. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "power/NuwaSleepWatchdog.h"

int main(void) {
    /* USB poll sleep guard: never sleep 150 ms while a button/touch inject is pending. */
    assert(nuwa_usb_poll_sleep_ms(1u, 0u, 1u) == 4u);
    assert(nuwa_usb_poll_sleep_ms(0u, 1u, 1u) == 4u);
    assert(nuwa_usb_poll_sleep_ms(0u, 0u, 1u) == 150u);
    assert(nuwa_usb_poll_sleep_ms(0u, 0u, 0u) == 20u);

    /* Wake watchdog: clears immediately once panelWakeHardware() succeeds (even before dbv > 0). */
    NuwaSleepWdgState w;
    nuwa_sleep_wdg_init(&w);
    assert(nuwa_sleep_wdg_should_ping(&w, 1000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
    nuwa_sleep_wdg_note_wake_req(&w, 1000000000ULL);
    assert(nuwa_sleep_wdg_should_ping(&w, 15000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);
    assert(nuwa_sleep_wdg_should_ping(&w, 16000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 0);
    nuwa_sleep_wdg_clear_wake(&w);
    assert(nuwa_sleep_wdg_should_ping(&w, 20000000000ULL, NUWA_SLEEP_WAKE_STUCK_NS) == 1);

    puts("TEST_NUWA_SLEEP_USB_POLL PASS");
    return 0;
}

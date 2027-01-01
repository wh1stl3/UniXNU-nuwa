/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host unit test (ASan+UBSan) for IBS-coherent BT sleep & closeAt race prevention (#68/#28). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaBtLifecyclePolicy.h"

int main(void) {
    /* Part 1: IBS-coherent sleep deadline policy (never gates UART behind qbt_core). */
    int quiesced = 0;

    /* Screen-off while powered & NOT yet gated by IBS: keep running qbt/geni deadlines. */
    uint64_t dl = nuwa_bt_sleep_deadline_step(1, 1, 0, &quiesced,
                                              1020000000ULL, 1050000000ULL,
                                              2000000000ULL, 0u);
    assert(quiesced == 0 && dl == 1020000000ULL);

    /* Screen-off once IBS has gated UART: quiesce to 0 Hz UINT64_MAX. */
    dl = nuwa_bt_sleep_deadline_step(1, 1, 1, &quiesced,
                                     1020000000ULL, 1050000000ULL,
                                     2000000000ULL, 0u);
    assert(quiesced == 1 && dl == UINT64_MAX);

    /* Screen-off while BT powered off: quiesce to 0 Hz UINT64_MAX. */
    dl = nuwa_bt_sleep_deadline_step(1, 0, 0, &quiesced,
                                     1020000000ULL, 1050000000ULL,
                                     2000000000ULL, 0u);
    assert(quiesced == 1 && dl == UINT64_MAX);

    /* Incoming wake/TX ungates UART while still in sleep: exit quiesce immediately. */
    dl = nuwa_bt_sleep_deadline_step(1, 1, 0, &quiesced,
                                     1020000000ULL, 1010000000ULL,
                                     2000000000ULL, 0u);
    assert(quiesced == 0 && dl == 1010000000ULL);

    /* Screen-on resumes normal deadlines including close_at. */
    dl = nuwa_bt_sleep_deadline_step(0, 1, 1, &quiesced,
                                     2000000000ULL, 2050000000ULL,
                                     3000000000ULL, 1500000000ULL);
    assert(quiesced == 0 && dl == 1500000000ULL);

    /* Part 2: closeAt stale-timer race prevention (#68). */
    NuwaBtCloseState st = {0u, 1u, 1};
    const uint64_t t0 = 10000000000ULL;

    /* Active -> inactive arms 1.5 s grace timer, does not close early. */
    assert(nuwa_bt_close_step(&st, 1, 0, 1u, 0u, t0) == 0);
    assert(st.close_at_ns == t0 + NUWA_BT_CLOSE_GRACE_NS);
    assert(nuwa_bt_close_step(&st, 1, 0, 1u, 0u, t0 + 1000000000ULL) == 0);

    /* powerOn command (cmd==1) while already powered MUST clear close_at_ns. */
    nuwa_bt_close_on_power_cmd(&st, 1u, 1);
    assert(st.close_at_ns == 0u);
    assert(nuwa_bt_close_step(&st, 1, 0, 1u, 0u, t0 + 5000000000ULL) == 0);

    /* Re-arm active -> inactive, then new connect() increments conn_count -> clears timer. */
    assert(nuwa_bt_close_step(&st, 1, 1, 1u, 0u, t0 + 6000000000ULL) == 0);
    assert(nuwa_bt_close_step(&st, 1, 0, 1u, 0u, t0 + 7000000000ULL) == 0);
    assert(st.close_at_ns != 0u);
    assert(nuwa_bt_close_step(&st, 1, 0, 2u, 0u, t0 + 9000000000ULL) == 0);
    assert(st.close_at_ns == 0u);

    /* Re-arm and verify pending_cmd blocks premature close past deadline. */
    assert(nuwa_bt_close_step(&st, 1, 1, 2u, 0u, t0 + 10000000000ULL) == 0);
    assert(nuwa_bt_close_step(&st, 1, 0, 2u, 0u, t0 + 11000000000ULL) == 0);
    assert(nuwa_bt_close_step(&st, 1, 0, 2u, 1u, t0 + 13000000000ULL) == 0);
    assert(nuwa_bt_close_step(&st, 1, 0, 2u, 0u, t0 + 13000000000ULL) == 1);

    /* powered == 0 resets state cleanly. */
    assert(nuwa_bt_close_step(&st, 0, 0, 3u, 0u, t0 + 14000000000ULL) == 0);
    assert(st.close_at_ns == 0u && st.service_active == 0 && st.last_connect_count == 3u);

    printf("TEST_NUWA_BT_SLEEP_POLICY PASS\n");
    return 0;
}

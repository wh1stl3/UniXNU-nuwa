/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for WI 50 ms run-gap filter & dynamic Prime parking (#62). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "power/NuwaSchedPolicy.h"
#include "power/NuwaPrimeParkPolicy.h"

static void test_wi_50ms_rungap_and_overrun_gate(void)
{
    struct nuwa_wi_frame_tracker tr;
    memset(&tr, 0, sizeof(tr));

    /* 10 Hz static clock (100 ms gap) must NEVER arm continuous run. */
    assert(NUWA_WI_MAX_FRAME_NS == 50000000ULL);
    assert(!nuwa_wi_frame_run_update(&tr, 0, 100000000ULL));
    assert(!nuwa_wi_frame_run_update(&tr, 0, 200000000ULL));
    assert(!nuwa_wi_frame_run_update(&tr, 0, 300000000ULL));

    /* 120 Hz (8.3 ms) arms on 2nd frame; occasional 45 ms hitch stays connected. */
    assert(nuwa_wi_frame_run_update(&tr, 0, 308300000ULL));
    assert(nuwa_wi_frame_run_update(&tr, 0, 353300000ULL));
    /* Gap > 50 ms (51 ms) resets the continuous run. */
    assert(!nuwa_wi_frame_run_update(&tr, 0, 404300000ULL));
    /* Next 60 Hz frame (16.6 ms) re-arms cleanly. */
    assert(nuwa_wi_frame_run_update(&tr, 0, 420900000ULL));

    /* Overrun boost gate: single static frame on CA_RENDER/COMPOSITOR blocked;
     * active touch first frame OR continuous run boosts immediately. */
    assert(!nuwa_wi_should_boost_overrun(0, false, true, false));
    assert(!nuwa_wi_should_boost_overrun(3, false, true, false));
    assert(nuwa_wi_should_boost_overrun(0, false, true, true));
    assert(nuwa_wi_should_boost_overrun(3, true, true, false));
    assert(!nuwa_wi_should_boost_overrun(0, true, false, true));
}

static void test_prime_park_static_and_scroll(void)
{
    struct nuwa_prime_park_state st;
    nuwa_prime_park_reset(&st);

    /* Immediate zero-latency unpark on Prime busy >= 35% (HyperOS up_migrate_prime=35). */
    assert(NUWA_PRIME_PARK_SELF_BUSY_PM == 350u);
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   false, false, 40u, 80u, 200u, 2u, 100000000ULL));
    assert(nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                  false, false, 40u, 80u, 200u, 2u, 50000000ULL));
    assert(nuwa_prime_park_combine_mask(0xFFu, st.parked) == 0x7Fu);
    assert(nuwa_prime_park_combine_mask(0xBFu, st.parked) == 0x3Fu);
    assert(nuwa_prime_park_combine_mask(0x9Fu, st.parked) == 0x1Fu);

    /* Light scroll parks at 250 ms when Gold < 45% and Prime < 25%. */
    nuwa_prime_park_reset(&st);
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   true, true, 120u, 320u, 700u, 8u, 200000000ULL));
    assert(nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                  true, true, 120u, 320u, 700u, 8u, 50000000ULL));

    /* Immediate zero-latency unpark on each pressure condition. */
    assert(!nuwa_prime_park_update(&st, true, true, true, true, false, false,
                                   false, false, 10u, 10u, 20u, 0u, 16000000ULL)); /* cold launch */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, true, false,
                                   false, false, 10u, 10u, 20u, 0u, 16000000ULL)); /* compute burst */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, true,
                                   false, false, 10u, 10u, 20u, 0u, 16000000ULL)); /* WI overrun */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   false, false, 450u, 10u, 20u, 0u, 16000000ULL)); /* Prime >= 45% */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   false, false, 10u, 650u, 700u, 0u, 16000000ULL)); /* Gold max >= 65% */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   false, false, 10u, 450u, 1600u, 0u, 16000000ULL)); /* Gold sum >= 160% */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, true, false, false, false,
                                   false, false, 10u, 10u, 20u, 35u, 16000000ULL)); /* GPU >= 35% */

    /* Disabled / display off / sched not ready always unparks. */
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, false, true, true, false, false, false,
                                   false, false, 0u, 0u, 0u, 0u, 16000000ULL));
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, false, true, false, false, false,
                                   false, false, 0u, 0u, 0u, 0u, 16000000ULL));
    st.parked = true;
    assert(!nuwa_prime_park_update(&st, true, true, false, false, false, false,
                                   false, false, 0u, 0u, 0u, 0u, 16000000ULL));
}

int main(void)
{
    test_wi_50ms_rungap_and_overrun_gate();
    test_prime_park_static_and_scroll();
    puts("TEST_NUWA_PRIME_PARK PASS");
    return 0;
}

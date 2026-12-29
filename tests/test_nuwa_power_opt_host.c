// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "power/NuwaPowerOptPolicy.h"

static void test_sched_boost_no_snowball(void) {
    const uint64_t t0 = 1000000000ULL;
    uint64_t until = nuwa_pwr_sched_boost_edge(0ULL, t0, 1u, 0u);
    assert(until == t0 + NUWA_PWR_TOUCH_BOOST_MAX_NS);

    /* Non-edge ticks during boost must NOT extend deadline (fixes 1080ms snowball). */
    for (uint64_t ms = 16; ms <= 500; ms += 16) {
        until = nuwa_pwr_sched_boost_edge(until, t0 + ms * 1000000ULL, 0u, 0u);
        assert(until == t0 + NUWA_PWR_TOUCH_BOOST_MAX_NS);
    }

    /* Static cut truncates remaining tail immediately. */
    const uint64_t t_cut = t0 + 200000000ULL;
    until = nuwa_pwr_sched_boost_edge(until, t_cut, 0u, 1u);
    assert(until == t_cut);

    /* New touch edge re-arms instantly. */
    until = nuwa_pwr_sched_boost_edge(until, t_cut + 5000000ULL, 1u, 0u);
    assert(until == t_cut + 5000000ULL + NUWA_PWR_TOUCH_BOOST_MAX_NS);
}

static void test_early_cut_and_mem_tier(void) {
    /* Active fling (recent flip or busy) must NOT be cut. */
    assert(nuwa_pwr_should_cut_boost(250000000ULL, 16000000ULL, 100u, 10u) == 0u);
    assert(nuwa_pwr_should_cut_boost(250000000ULL, 200000000ULL, 300u, 10u) == 0u);
    assert(nuwa_pwr_should_cut_boost(100000000ULL, 200000000ULL, 50u, 10u) == 0u);
    assert(nuwa_pwr_should_cut_boost(250000000ULL, 200000000ULL, 50u, 3u) == 0u);
    /* Stopped gesture with low busy + 6 idle windows releases early. */
    assert(nuwa_pwr_should_cut_boost(200000000ULL, 150000000ULL, 80u, 6u) == 1u);

    /* Video caps DDR at Tier 1 when not boosting; boost still gets Tier 2. */
    assert(nuwa_pwr_mem_tier_cap(2u, 1u, 0u) == 1u);
    assert(nuwa_pwr_mem_tier_cap(2u, 1u, 1u) == 2u);
    assert(nuwa_pwr_mem_tier_cap(0u, 1u, 0u) == 0u);

    assert(nuwa_pwr_mem_down_hold_ns(0u, 2u, 1u) == 0ULL);
    assert(nuwa_pwr_mem_down_hold_ns(1u, 2u, 1u) == 160000000ULL);
    assert(nuwa_pwr_mem_down_hold_ns(1u, 2u, 0u) == 320000000ULL);
    assert(nuwa_pwr_mem_down_hold_ns(1u, 1u, 1u) == 240000000ULL);
}

static void test_video_ltpo_ifpc_and_usb_poll(void) {
    struct nuwa_video_tracker vt;
    nuwa_video_tracker_init(&vt);
    assert(nuwa_video_active_step(&vt, 0u, 0u, 1000000000ULL) == 0u);
    assert(nuwa_video_active_step(&vt, 1u, 10u, 1000000000ULL) == 1u);
    assert(nuwa_video_active_step(&vt, 1u, 10u, 1400000000ULL) == 1u);
    assert(nuwa_video_active_step(&vt, 1u, 10u, 1600000000ULL) == 0u);
    assert(nuwa_video_active_step(&vt, 0u, 11u, 1700000000ULL) == 0u);

    /* LTPO: boost/off=120Hz, video=60Hz, idle 2s=60Hz, idle 5s=30Hz. */
    assert(nuwa_pwr_ltpo_target_div(1u, 1u, 1u, 0u, 0ULL) == 1u);
    assert(nuwa_pwr_ltpo_target_div(1u, 0u, 1u, 0u, 0ULL) == 2u);
    assert(nuwa_pwr_ltpo_target_div(1u, 0u, 0u, 1u, 2500000000ULL) == 2u);
    assert(nuwa_pwr_ltpo_target_div(1u, 0u, 0u, 1u, 5500000000ULL) == 4u);
    assert(nuwa_pwr_ltpo_target_div(0u, 0u, 1u, 1u, 9000000000ULL) == 1u);

    /* GPU IFPC: light video/idle refresh must NOT block IFPC; touch/high OPP/heavy busy must. */
    assert(nuwa_pwr_gpu_interactive(0u, 0u, 1u, 8u, 900u, 1u, 0u, 0ULL) == 0u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 0u, 2u, 100u, 1u, 1u, 16000000ULL) == 0u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 0u, 2u, 100u, 0u, 0u, 1000000000ULL) == 0u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 1u, 2u, 100u, 0u, 0u, 1000000000ULL) == 1u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 0u, 5u, 100u, 0u, 0u, 1000000000ULL) == 1u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 0u, 2u, 300u, 0u, 0u, 1000000000ULL) == 1u);
    assert(nuwa_pwr_gpu_interactive(0u, 1u, 0u, 2u, 100u, 1u, 0u, 100000000ULL) == 1u);

    assert(nuwa_pwr_usb_poll_ms(1u, 1u, 1u) == 4u);
    assert(nuwa_pwr_usb_poll_ms(0u, 0u, 1u) == 150u);
    assert(nuwa_pwr_usb_poll_ms(0u, 1u, 1u) == 20u);
    assert(nuwa_pwr_usb_poll_ms(0u, 1u, 0u) == 50u);
}

int main(void) {
    test_sched_boost_no_snowball();
    test_early_cut_and_mem_tier();
    test_video_ltpo_ifpc_and_usb_poll();
    printf("PASS test_nuwa_power_opt_host\n");
    return 0;
}

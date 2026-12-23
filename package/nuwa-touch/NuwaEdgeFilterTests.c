/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan/UBSan test suite for OEM curved-edge palm rejection (NuwaEdgeFilter.h). */
#include "NuwaEdgeFilter.h"

#include <assert.h>
#include <stdio.h>

static void test_zoned_classification(void) {
    assert(nuwa_edge_classify(7200, 16000) == NUWA_EDGE_ZONE_INTERIOR);
    assert(nuwa_edge_classify(40, 10000) == NUWA_EDGE_ZONE_DEAD_BEZEL);
    assert(nuwa_edge_classify(14360, 10000) == NUWA_EDGE_ZONE_DEAD_BEZEL);
    assert(nuwa_edge_classify(120, 10000) == NUWA_EDGE_ZONE_INNER_EDGE);
    assert(nuwa_edge_classify(14280, 10000) == NUWA_EDGE_ZONE_INNER_EDGE);
    assert(nuwa_edge_classify(180, 10000) == NUWA_EDGE_ZONE_INTERIOR);
    assert(nuwa_edge_classify(14220, 10000) == NUWA_EDGE_ZONE_INTERIOR);
    /* Exemptions: bottom keyboard/home-bar & top status bar / CC pull-down. */
    assert(nuwa_edge_classify(20, 21000) == NUWA_EDGE_ZONE_EXEMPT);
    assert(nuwa_edge_classify(14380, 31500) == NUWA_EDGE_ZONE_EXEMPT);
    assert(nuwa_edge_classify(14380, 600) == NUWA_EDGE_ZONE_EXEMPT);
    assert(nuwa_edge_classify(20, 1399) == NUWA_EDGE_ZONE_EXEMPT);
    assert(nuwa_edge_classify(20, 1400) == NUWA_EDGE_ZONE_DEAD_BEZEL);
}

static void test_static_palm_suppressed_no_replay(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point palm = {30, 12000, 0};

    struct nuwa_edge_decision d = nuwa_edge_filter_step(&st, false, &palm, 1, 1000);
    assert(d.action == NUWA_EDGE_ACT_NONE && st.palm_suppressed);
    assert(st.slots[0].state == NUWA_EDGE_SLOT_SUPPRESSED_DEAD);

    /* Hold past tap threshold (500 ms). */
    d = nuwa_edge_filter_step(&st, false, &palm, 1, 1500);
    assert(d.action == NUWA_EDGE_ACT_NONE);

    /* Lift after 600 ms -> NO replay tap. */
    d = nuwa_edge_filter_step(&st, false, NULL, 0, 1600);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    assert(st.replayed_taps == 0u);
    assert(st.slots[0].state == NUWA_EDGE_SLOT_IDLE);
}

static void test_edge_tap_replay(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point tap = {55, 8000, 2};
    struct nuwa_edge_point tap_jitter = {70, 8030, 2};

    /* Dead-bezel quick tap: suppressed on down, replayed cleanly on lift. */
    struct nuwa_edge_decision d = nuwa_edge_filter_step(&st, false, &tap, 1, 2000);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    d = nuwa_edge_filter_step(&st, false, &tap_jitter, 1, 2060);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    d = nuwa_edge_filter_step(&st, false, NULL, 0, 2120);
    assert(d.action == NUWA_EDGE_ACT_REPLAY_TAP);
    assert(d.replay_x == 55 && d.replay_y == 8000 && d.replay_id == 2);
    assert(st.replayed_taps == 1u);

    /* Inner-edge right-side quick tap (150 ms, drift 50 <= 80). */
    struct nuwa_edge_point itap = {14260, 9000, 3};
    struct nuwa_edge_point itap2 = {14210, 9020, 3};
    d = nuwa_edge_filter_step(&st, false, &itap, 1, 3000);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    d = nuwa_edge_filter_step(&st, false, &itap2, 1, 3080);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    d = nuwa_edge_filter_step(&st, false, NULL, 0, 3150);
    assert(d.action == NUWA_EDGE_ACT_REPLAY_TAP);
    assert(d.replay_x == 14260 && d.replay_y == 9000 && d.replay_id == 3);
    assert(st.replayed_taps == 2u);
}

static void test_edge_back_swipe_release(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point p0 = {40, 14000, 0};
    struct nuwa_edge_point p1 = {170, 14020, 0}; /* inward dx = +130 >= 120 */
    struct nuwa_edge_point p2 = {600, 14050, 0};

    assert(nuwa_edge_filter_step(&st, false, &p0, 1, 4000).action == NUWA_EDGE_ACT_NONE);
    struct nuwa_edge_decision d = nuwa_edge_filter_step(&st, false, &p1, 1, 4030);
    assert(d.action == NUWA_EDGE_ACT_CONTACT && d.index == 0);
    assert(st.swipe_releases == 1u);
    d = nuwa_edge_filter_step(&st, true, &p2, 1, 4060);
    assert(d.action == NUWA_EDGE_ACT_CONTACT && d.index == 0);
    d = nuwa_edge_filter_step(&st, true, NULL, 0, 4090);
    assert(d.action == NUWA_EDGE_ACT_UP);
    assert(st.replayed_taps == 0u);
}

static void test_right_inner_edge_swipe(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point p0 = {14260, 12000, 1};
    struct nuwa_edge_point p1 = {14160, 12010, 1}; /* inward dx = 100 >= 90 */

    assert(nuwa_edge_filter_step(&st, false, &p0, 1, 5000).action == NUWA_EDGE_ACT_NONE);
    struct nuwa_edge_decision d = nuwa_edge_filter_step(&st, false, &p1, 1, 5020);
    assert(d.action == NUWA_EDGE_ACT_CONTACT && d.index == 0);
    assert(st.swipe_releases == 1u);
}

static void test_vertical_palm_slide_locks(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point p0 = {35, 10000, 0};
    struct nuwa_edge_point p1 = {55, 10500, 0}; /* dy = 500 >= 200, inward = 20 */
    struct nuwa_edge_point p2 = {190, 10520, 0}; /* even drifting inward stays PALM_LOCKED unless interior */

    assert(nuwa_edge_filter_step(&st, false, &p0, 1, 6000).action == NUWA_EDGE_ACT_NONE);
    assert(nuwa_edge_filter_step(&st, false, &p1, 1, 6040).action == NUWA_EDGE_ACT_NONE);
    assert(st.slots[0].state == NUWA_EDGE_SLOT_PALM_LOCKED);
    assert(st.palm_locks == 1u);
    assert(nuwa_edge_filter_step(&st, false, &p2, 1, 6080).action == NUWA_EDGE_ACT_NONE);
    assert(nuwa_edge_filter_step(&st, false, NULL, 0, 6100).action == NUWA_EDGE_ACT_NONE);
    assert(st.replayed_taps == 0u);
}

static void test_multifinger_concurrency(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point palm = {25, 11000, 0};
    struct nuwa_edge_point two[2] = {{25, 11000, 0}, {7200, 15000, 1}};

    /* Frame 1: left bezel grip on slot 0. */
    assert(nuwa_edge_filter_step(&st, false, &palm, 1, 7000).action == NUWA_EDGE_ACT_NONE);
    /* Frame 2: interior finger on slot 1 arrives -> promoted immediately, marks slot 0 promoted_other. */
    struct nuwa_edge_decision d = nuwa_edge_filter_step(&st, false, two, 2, 7020);
    assert(d.action == NUWA_EDGE_ACT_CONTACT && d.index == 1);
    assert(st.slots[0].promoted_other);
    /* Frame 3: interior finger lifts, bezel finger remains (hid_down was true -> caller sends UP). */
    d = nuwa_edge_filter_step(&st, true, &palm, 1, 7060);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    /* Frame 4: bezel finger lifts quickly (<220ms) -> MUST NOT replay spurious tap! */
    d = nuwa_edge_filter_step(&st, false, NULL, 0, 7090);
    assert(d.action == NUWA_EDGE_ACT_NONE);
    assert(st.replayed_taps == 0u);
}

static void test_exempt_and_bounds(void) {
    struct nuwa_edge_filter_state st = {0};
    struct nuwa_edge_point kbd = {15, 25000, 0};
    struct nuwa_edge_point cc = {14390, 500, 1};
    struct nuwa_edge_point oob = {5000, 5000, 25}; /* id >= NUWA_EDGE_MAX_SLOTS safely ignored */

    assert(nuwa_edge_filter_step(&st, false, &kbd, 1, 8000).action == NUWA_EDGE_ACT_CONTACT);
    assert(nuwa_edge_filter_step(&st, false, NULL, 0, 8020).action == NUWA_EDGE_ACT_NONE);
    assert(nuwa_edge_filter_step(&st, false, &cc, 1, 8040).action == NUWA_EDGE_ACT_CONTACT);
    assert(nuwa_edge_filter_step(&st, false, &oob, 1, 8060).action == NUWA_EDGE_ACT_NONE);
    assert(nuwa_edge_filter_step(NULL, false, &kbd, 1, 8080).action == NUWA_EDGE_ACT_NONE);

    /* Legacy select wrapper compatibility. */
    struct nuwa_edge_filter_state leg = {0};
    assert(nuwa_edge_filter_select(&leg, false, &kbd, 1) == 0);
    assert(nuwa_edge_filter_select(&leg, false, NULL, 0) == -1);
    struct nuwa_edge_point bz = {20, 10000, 4};
    assert(nuwa_edge_filter_select(&leg, false, &bz, 1) == -1);
}

int main(void) {
    test_zoned_classification();
    test_static_palm_suppressed_no_replay();
    test_edge_tap_replay();
    test_edge_back_swipe_release();
    test_right_inner_edge_swipe();
    test_vertical_palm_slide_locks();
    test_multifinger_concurrency();
    test_exempt_and_bounds();
    printf("PASS: NuwaEdgeFilter OEM curved-edge palm rejection tests (8 groups)\n");
    return 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "NuwaBacklightCurve.h"
#include "NuwaWakeRampPolicy.h"

static uint32_t pct_to_logical(uint32_t pct) {
    return NUWA_BL_MIN_LEVEL + (NUWA_BL_SPAN * pct + 50u) / 100u;
}

static void test_endpoints_and_sanitize(void) {
    assert(nuwa_bl_curve_sanitize_mode(0u) == NUWA_BL_CURVE_LINEAR);
    assert(nuwa_bl_curve_sanitize_mode(1u) == NUWA_BL_CURVE_GAMMA_20);
    assert(nuwa_bl_curve_sanitize_mode(2u) == NUWA_BL_CURVE_GAMMA_22);
    assert(nuwa_bl_curve_sanitize_mode(3u) == NUWA_BL_CURVE_GAMMA_24);
    assert(nuwa_bl_curve_sanitize_mode(4u) == NUWA_BL_CURVE_DEFAULT);
    assert(nuwa_bl_curve_sanitize_mode(99u) == NUWA_BL_CURVE_DEFAULT);
    assert(nuwa_bl_curve_sanitize_mode(UINT32_MAX) == NUWA_BL_CURVE_DEFAULT);

    assert(nuwa_bl_curve_mid_nits(NUWA_BL_CURVE_LINEAR) == 140u);
    assert(nuwa_bl_curve_mid_nits(NUWA_BL_CURVE_GAMMA_20) == 251u);
    assert(nuwa_bl_curve_mid_nits(NUWA_BL_CURVE_GAMMA_22) == 251u);
    assert(nuwa_bl_curve_mid_nits(NUWA_BL_CURVE_GAMMA_24) == 251u);
    assert(nuwa_bl_curve_mid_nits(99u) == 251u);

    const uint32_t modes[] = {0u, 1u, 2u, 3u, 4u, UINT32_MAX};
    for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); ++m) {
        const uint32_t mode = modes[m];
        assert(nuwa_bl_curve_map(0u, mode) == 0u);
        for (uint32_t v = 1u; v <= NUWA_BL_MIN_LEVEL; ++v) {
            assert(nuwa_bl_curve_map(v, mode) == NUWA_BL_MIN_LEVEL);
        }
        assert(nuwa_bl_curve_map(NUWA_BL_MAX_LEVEL, mode) == NUWA_BL_MAX_LEVEL);
        assert(nuwa_bl_curve_map(2048u, mode) == NUWA_BL_MAX_LEVEL);
        assert(nuwa_bl_curve_map(0xffffu, mode) == NUWA_BL_MAX_LEVEL);
        assert(nuwa_bl_curve_map(UINT32_MAX, mode) == NUWA_BL_MAX_LEVEL);
    }
}

static void test_monotonic_and_convex(void) {
    for (uint32_t mode = 0u; mode <= 3u; ++mode) {
        uint32_t prev = 0u;
        for (uint32_t x = 0u; x <= NUWA_BL_MAX_LEVEL; ++x) {
            const uint32_t y = nuwa_bl_curve_map(x, mode);
            if (x == 0u) {
                assert(y == 0u);
            } else {
                assert(y >= NUWA_BL_MIN_LEVEL && y <= NUWA_BL_MAX_LEVEL);
            }
            assert(y >= prev);
            if (mode == NUWA_BL_CURVE_LINEAR && x >= NUWA_BL_MIN_LEVEL) {
                assert(y == x);
            }
            prev = y;
        }
        if (mode != NUWA_BL_CURVE_LINEAR) {
            const uint32_t v0   = nuwa_bl_curve_map(pct_to_logical(0u), mode);
            const uint32_t v10  = nuwa_bl_curve_map(pct_to_logical(10u), mode);
            const uint32_t v25  = nuwa_bl_curve_map(pct_to_logical(25u), mode);
            const uint32_t v50  = nuwa_bl_curve_map(pct_to_logical(50u), mode);
            const uint32_t v75  = nuwa_bl_curve_map(pct_to_logical(75u), mode);
            const uint32_t v100 = nuwa_bl_curve_map(pct_to_logical(100u), mode);
            const uint32_t d1 = v25 - v0;
            const uint32_t d2 = v50 - v25;
            const uint32_t d3 = v75 - v50;
            const uint32_t d4 = v100 - v75;
            /* Strictly "slow first, fast later" across quartiles. */
            assert(d1 < d2 && d2 < d3 && d3 < d4);
            assert(v10 > v0 && v10 < v25);
        }
    }
    /* Verify default gamma 2.2 expected perceptual targets. */
    assert(nuwa_bl_curve_map(pct_to_logical(10u), NUWA_BL_CURVE_GAMMA_22) >= 18u);
    assert(nuwa_bl_curve_map(pct_to_logical(10u), NUWA_BL_CURVE_GAMMA_22) <= 25u);
    assert(nuwa_bl_curve_map(pct_to_logical(25u), NUWA_BL_CURVE_GAMMA_22) >= 98u);
    assert(nuwa_bl_curve_map(pct_to_logical(25u), NUWA_BL_CURVE_GAMMA_22) <= 112u);
    assert(nuwa_bl_curve_map(pct_to_logical(50u), NUWA_BL_CURVE_GAMMA_22) >= 440u);
    assert(nuwa_bl_curve_map(pct_to_logical(50u), NUWA_BL_CURVE_GAMMA_22) <= 465u);
    assert(nuwa_bl_curve_map(pct_to_logical(75u), NUWA_BL_CURVE_GAMMA_22) >= 1075u);
    assert(nuwa_bl_curve_map(pct_to_logical(75u), NUWA_BL_CURVE_GAMMA_22) <= 1105u);
    assert(nuwa_bl_curve_map(pct_to_logical(100u), NUWA_BL_CURVE_GAMMA_22) == 2047u);
}

static void test_wake_ramp_integration(void) {
    struct nuwa_wake_ramp r;
    nuwa_wake_ramp_init(&r);
    const uint32_t pcts[] = {10u, 25u, 50u, 75u, 100u};

    /* <3s screen-off: no panel sleep, pass-through at all 5 stops. */
    for (size_t i = 0; i < 5; ++i) {
        const uint32_t want = nuwa_bl_curve_map(pct_to_logical(pcts[i]), NUWA_BL_CURVE_DEFAULT);
        uint32_t delay = 99u;
        const uint32_t out = nuwa_wake_ramp_step(&r, want, 1000u + i, &delay);
        assert(out == want && delay == 0u);
    }

    /* >5s deep sleep wake: 10% (DBV~21 <= 48) skips ramp; 25..100% ramp smoothly to target. */
    for (size_t i = 0; i < 5; ++i) {
        const uint32_t want = nuwa_bl_curve_map(pct_to_logical(pcts[i]), NUWA_BL_CURVE_DEFAULT);
        nuwa_wake_ramp_on_panel_sleep(&r);
        nuwa_wake_ramp_on_panel_wake(&r, 1000u);
        uint32_t delay = 0u;
        uint32_t prev = nuwa_wake_ramp_step(&r, want, 1000u, &delay);
        if (want <= NUWA_WAKE_RAMP_START_THRESHOLD) {
            assert(prev == want && delay == 0u);
            continue;
        }
        assert(prev == NUWA_WAKE_RAMP_MIN_LEVEL && delay > 0u);
        uint64_t t = 1000u;
        for (int step = 0; step < 30 && delay > 0u; ++step) {
            t += delay;
            const uint32_t cur = nuwa_wake_ramp_step(&r, want, t, &delay);
            assert(cur >= prev && cur <= want);
            prev = cur;
        }
        assert(prev == want && delay == 0u);
    }

    /* Mid-ramp screen-off (0) cancels immediately. */
    const uint32_t target = nuwa_bl_curve_map(pct_to_logical(75u), NUWA_BL_CURVE_DEFAULT);
    nuwa_wake_ramp_on_panel_sleep(&r);
    nuwa_wake_ramp_on_panel_wake(&r, 2000u);
    uint32_t delay = 0u;
    (void)nuwa_wake_ramp_step(&r, target, 2000u, &delay);
    assert(delay > 0u);
    assert(nuwa_wake_ramp_step(&r, 0u, 2030u, &delay) == 0u);
    assert(delay == 0u);
}

static void test_fuzz(void) {
    uint32_t rng = 0x13579bdfu;
    for (uint32_t i = 0; i < 20000u; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const uint32_t mode = (rng >> 28) & 0x7u;
        const uint32_t x1 = rng & 0xfffu;
        rng = rng * 1664525u + 1013904223u;
        const uint32_t x2 = rng & 0xfffu;
        const uint32_t y1 = nuwa_bl_curve_map(x1, mode);
        const uint32_t y2 = nuwa_bl_curve_map(x2, mode);
        assert(y1 <= NUWA_BL_MAX_LEVEL && y2 <= NUWA_BL_MAX_LEVEL);
        if (x1 == 0u) assert(y1 == 0u);
        if (x1 <= x2) assert(y1 <= y2);
    }
}

int main(void) {
    test_endpoints_and_sanitize();
    test_monotonic_and_convex();
    test_wake_ramp_integration();
    test_fuzz();
    printf("PASS test_nuwa_backlight_curve_host (g22: 10%%=%u 25%%=%u 50%%=%u 75%%=%u 100%%=%u)\n",
           nuwa_bl_curve_map(pct_to_logical(10u), NUWA_BL_CURVE_GAMMA_22),
           nuwa_bl_curve_map(pct_to_logical(25u), NUWA_BL_CURVE_GAMMA_22),
           nuwa_bl_curve_map(pct_to_logical(50u), NUWA_BL_CURVE_GAMMA_22),
           nuwa_bl_curve_map(pct_to_logical(75u), NUWA_BL_CURVE_GAMMA_22),
           nuwa_bl_curve_map(pct_to_logical(100u), NUWA_BL_CURVE_GAMMA_22));
    return 0;
}

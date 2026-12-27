/* Host unit test for NuwaTapToWakeCore.h (double-tap, single-tap, anti-false-wake). */
#include <assert.h>
#include <stdio.h>
#include "NuwaTapToWakeCore.h"

static nuwa_ttw_action_t tap_at(nuwa_ttw_state_t *st, int32_t x, int32_t y, uint64_t down_ns, uint64_t dur_ns) {
    assert(nuwa_ttw_on_touch_xy(st, 0, 1, x, y, down_ns) == NUWA_TTW_SUPPRESS);
    return nuwa_ttw_on_touch_xy(st, 1, 0, x, y, down_ns + dur_ns);
}

int main(void) {
    nuwa_ttw_state_t st;
    nuwa_ttw_init(&st, 2u); /* double-tap default */
    uint64_t t = 1000000000ULL;

    /* Awake: pass-through */
    assert(nuwa_ttw_on_touch_xy(&st, 0, 1, 720, 1600, t) == NUWA_TTW_PASS_THROUGH);

    /* Sleep with active contact: must lift before arming */
    nuwa_ttw_on_display_power(&st, 0u, t, 1u);
    assert(nuwa_ttw_on_touch_xy(&st, 1, 0, 720, 1600, t + 800000000ULL) == NUWA_TTW_SUPPRESS);
    assert(st.had_contacts_at_sleep == 0u);

    /* Double-tap inside 600ms grace rejected */
    nuwa_ttw_on_display_power(&st, 1u, t, 0u);
    nuwa_ttw_on_display_power(&st, 0u, t, 0u);
    nuwa_ttw_sync_contacts_at_sleep(&st, 0u);
    assert(tap_at(&st, 720, 1600, t + 100000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 720, 1600, t + 300000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);

    /* Happy path: double-tap after grace */
    uint64_t base = t + 1000000000ULL;
    assert(tap_at(&st, 720, 1600, base, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 740, 1620, base + 220000000ULL, 80000000ULL) == NUWA_TTW_WAKE);
    assert(st.wake_pulses == 1u);

    /* Post-wake 1200ms debounce rejects immediate re-double-tap */
    uint64_t cool = base + 500000000ULL;
    assert(tap_at(&st, 720, 1600, cool, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 720, 1600, cool + 200000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(st.wake_pulses == 1u);

    /* Gap > 450ms refreshes tap1 instead of waking */
    uint64_t g = base + 2000000000ULL;
    assert(tap_at(&st, 720, 1600, g, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 720, 1600, g + 600000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS); /* becomes new tap1 */
    assert(tap_at(&st, 720, 1600, g + 800000000ULL, 80000000ULL) == NUWA_TTW_WAKE);
    assert(st.wake_pulses == 2u);

    /* Distance > 144x320 refreshes tap1 */
    uint64_t d = g + 3000000000ULL;
    assert(tap_at(&st, 500, 1600, d, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 700, 1600, d + 200000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS); /* dx=200 > 144 */
    assert(tap_at(&st, 700, 1600, d + 400000000ULL, 80000000ULL) == NUWA_TTW_WAKE);
    assert(st.wake_pulses == 3u);

    /* Bezel edge, palm (2 fingers), controller reset, and clock rollback guards */
    uint64_t e = d + 3000000000ULL;
    assert(tap_at(&st, 10, 1600, e, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 10, 1600, e + 200000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(tap_at(&st, 720, 1600, e + 1000000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);
    nuwa_ttw_on_controller_reset(&st);
    assert(tap_at(&st, 720, 1600, e + 1200000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS); /* tap1 was cleared */
    assert(nuwa_ttw_on_touch_xy(&st, 0, 2, 720, 1600, e + 1400000000ULL) == NUWA_TTW_SUPPRESS);
    assert(nuwa_ttw_on_touch_xy(&st, 2, 0, 720, 1600, e + 1500000000ULL) == NUWA_TTW_SUPPRESS);
    assert(st.wake_pulses == 3u);

    /* Single-tap mode compatibility */
    nuwa_ttw_init(&st, 1u);
    nuwa_ttw_on_display_power(&st, 0u, 1000000000ULL, 0u);
    assert(tap_at(&st, 720, 1600, 2000000000ULL, 80000000ULL) == NUWA_TTW_WAKE);
    assert(st.wake_pulses == 1u);

    /* Mode 0 never wakes */
    nuwa_ttw_init(&st, 0u);
    nuwa_ttw_on_display_power(&st, 0u, 1000000000ULL, 0u);
    assert(tap_at(&st, 720, 1600, 2000000000ULL, 80000000ULL) == NUWA_TTW_SUPPRESS);
    assert(st.wake_pulses == 0u);

    printf("TEST_NUWA_TAP_TO_WAKE PASS\n");
    return 0;
}

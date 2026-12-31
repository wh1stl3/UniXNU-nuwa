/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include "NuwaEmCycleDebounce.h"

int main(void) {
    /* Deadband mirror matches NuwaPanelCore.h sanitizePanelDbv(). */
    assert(nuwa_em16_mirror_sanitize_dbv(326u) == 325u);
    assert(nuwa_em16_mirror_sanitize_dbv(328u) == 325u);
    assert(nuwa_em16_mirror_sanitize_dbv(329u) == 332u);
    assert(nuwa_em16_mirror_sanitize_dbv(331u) == 332u);
    assert(nuwa_em16_mirror_sanitize_dbv(335u) == 335u);

    /* Unknown shadow initializes immediately and ignores 0 (panel sleep). */
    assert(nuwa_em16_shadow_after_send(-1, 0u) == -1);
    assert(nuwa_em16_shadow_after_send(-1, 400u) == 0);
    assert(nuwa_em16_shadow_after_send(-1, 300u) == 1);

    /* Inside 2 s dwell window, flips across 325/336 are held safely. */
    assert(nuwa_em16_debounced_target(320u, 0, 1000ULL, 2500ULL) == NUWA_EM16_HOLD_ABOVE_ENTER);
    assert(nuwa_em16_debounced_target(327u, 0, 1000ULL, 2500ULL) == NUWA_EM16_HOLD_ABOVE_ENTER);
    assert(nuwa_em16_debounced_target(340u, 1, 1000ULL, 2500ULL) == NUWA_EM16_HOLD_BELOW_EXIT);
    assert(nuwa_em16_debounced_target(336u, 1, 1000ULL, 2500ULL) == NUWA_EM16_HOLD_BELOW_EXIT);

    /* Same-side jitter passes through unchanged. */
    assert(nuwa_em16_debounced_target(333u, 0, 1000ULL, 2500ULL) == 333u);
    assert(nuwa_em16_debounced_target(334u, 1, 1000ULL, 2500ULL) == 334u);

    /* Panel off (0) and unknown shadow pass through unchanged. */
    assert(nuwa_em16_debounced_target(0u, 1, 1000ULL, 2500ULL) == 0u);
    assert(nuwa_em16_debounced_target(320u, -1, 1000ULL, 2500ULL) == 320u);

    /* Once dwell expires, transition is allowed and shadow flips with hysteresis. */
    assert(nuwa_em16_debounced_target(320u, 0, 2500ULL, 2500ULL) == 320u);
    assert(nuwa_em16_shadow_after_send(0, 320u) == 1);
    assert(nuwa_em16_shadow_after_send(1, 335u) == 1);
    assert(nuwa_em16_shadow_after_send(1, 336u) == 0);
    assert(nuwa_em16_shadow_after_send(0, 326u) == 1);

    printf("test_nuwa_em_cycle_debounce_host: PASS\n");
    return 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include "FuxiButtonsCore.h"

int main(void) {
    FuxiButtonsState st = {};
    // 1. Power asserts immediately on first valid sample (0ms SW delay, HW PON debounced)
    assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    // 2. Volume Up requires 2 consecutive samples (8ms) to filter glitch
    assert(fuxi_buttons_sample(&st, 2u | 4u, true) == 2u);
    assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    assert(fuxi_buttons_sample(&st, 2u | 4u, true) == 2u);
    assert(fuxi_buttons_sample(&st, 2u | 4u, true) == (2u | 4u));
    // 3. Hold for 3 ticks (12ms) then release (2 consecutive 0s)
    for (int i = 0; i < 3; ++i) {
        assert(fuxi_buttons_sample(&st, 2u | 4u, true) == (2u | 4u));
    }
    assert(fuxi_buttons_sample(&st, 0u, true) == (2u | 4u));
    assert(fuxi_buttons_sample(&st, 0u, true) == 0u);
    // 4. Bounce within 4-tick (16ms) cooldown must NOT re-trigger Power
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    // 5. After cooldown expires, Power works normally again
    for (int i = 0; i < 4; ++i) {
        (void)fuxi_buttons_sample(&st, 0u, true);
    }
    assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    printf("FUXI_BUTTONS_CORE_TEST_OK\n");
    return 0;
}

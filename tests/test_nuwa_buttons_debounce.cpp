// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <assert.h>
#include <stdio.h>
#include "FuxiButtonsCore.h"

int main(void) {
    FuxiButtonsState st = {};
    // 1. Single-sample 4ms glitch on Power must NOT fire
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    assert(fuxi_buttons_sample(&st, 0u, true) == 0u);
    // 2. Two consecutive samples assert Power
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    // 3. Hold for 8 ticks (32ms) then release (2 consecutive 0s)
    for (int i = 0; i < 8; ++i) {
        assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    }
    assert(fuxi_buttons_sample(&st, 0u, true) == 2u);
    assert(fuxi_buttons_sample(&st, 0u, true) == 0u);
    // 4. Bounce within 20-tick (80ms) cooldown must NOT re-trigger Power
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    // 5. After cooldown expires, Power works normally again
    for (int i = 0; i < 20; ++i) {
        (void)fuxi_buttons_sample(&st, 0u, true);
    }
    assert(fuxi_buttons_sample(&st, 2u, true) == 0u);
    assert(fuxi_buttons_sample(&st, 2u, true) == 2u);
    printf("FUXI_BUTTONS_CORE_TEST_OK\n");
    return 0;
}

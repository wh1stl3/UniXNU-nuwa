/* Host unit test for NuwaButtonCore.h debounce and bounce guard. */
#include <assert.h>
#include <stdio.h>
#include "NuwaButtonCore.h"

int main(void) {
    struct nuwa_btn_debounce db;
    nuwa_btn_debounce_init(&db, 0u);
    const uint32_t kPower = 1u << 1, kVolUp = 1u << 2;
    uint64_t wait_ns = 0;

    /* PON power key passes through immediately */
    assert(nuwa_btn_debounce_step(&db, kPower, kVolUp, 0, &wait_ns) == kPower);
    assert(wait_ns == 0);
    assert(nuwa_btn_debounce_step(&db, 0, kVolUp, 1000000ULL, &wait_ns) == 0);

    /* vol_up short glitch (<32 ms) is filtered */
    assert(nuwa_btn_debounce_step(&db, kVolUp, kVolUp, 10000000ULL, &wait_ns) == 0);
    assert(wait_ns == NUWA_BTN_DEBOUNCE_VOLUP_NS);
    assert(nuwa_btn_debounce_step(&db, 0, kVolUp, 20000000ULL, &wait_ns) == 0);
    assert(wait_ns == 0);
    assert(db.debounced_glitches == 1u);

    /* vol_up stable press (>=32 ms) commits */
    assert(nuwa_btn_debounce_step(&db, kVolUp, kVolUp, 50000000ULL, &wait_ns) == 0);
    assert(nuwa_btn_debounce_step(&db, kVolUp, kVolUp, 82000000ULL, &wait_ns) == kVolUp);
    assert(wait_ns == 0);

    /* 40 ms release bounce guard suppresses phantom missed click */
    db.last_release_ns[1] = 100000000ULL;
    assert(nuwa_btn_filter_missed(&db, kPower, 0, 0, 120000000ULL) == 0u);
    assert(nuwa_btn_filter_missed(&db, kPower, 0, 0, 150000000ULL) == kPower);
    assert(db.missed_clicks == 1u);

    printf("TEST_NUWA_BUTTON_CORE PASS\n");
    return 0;
}

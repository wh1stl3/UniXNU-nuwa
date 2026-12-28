/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../NuwaPanelLtpoPolicy.h"

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

int main(void) {
    struct nuwa_ltpo_state st;
    nuwa_ltpo_init(&st, 1u);

    /* 1. Static idle ladder: 120 -> 60 (2s) -> 30 (5s) -> 10 (8s, high DBV only) */
    uint64_t t = 1000000000ULL;
    assert(nuwa_ltpo_note_touch(&st, t) == NUWA_LTPO_DIV_120HZ);
    assert(nuwa_ltpo_eval_idle(&st, t + 1900000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_120HZ);
    assert(nuwa_ltpo_eval_idle(&st, t + 2000000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_60HZ);
    assert(nuwa_ltpo_eval_idle(&st, t + 5000000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_30HZ);
    assert(nuwa_ltpo_eval_idle(&st, t + 8000000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_10HZ);

    /* 2. Low-brightness EM16 guard: DBV <= 325 must NOT drop to 10 Hz or allow BD 23 */
    assert(nuwa_ltpo_eval_idle(&st, t + 9000000000ULL, 325u, 0u) == NUWA_LTPO_DIV_30HZ);
    assert(nuwa_ltpo_auto_bd23_allowed(325u, 0u) == 0);
    assert(nuwa_ltpo_auto_bd23_allowed(326u, 0u) == 1);
    assert(nuwa_ltpo_auto_bd23_allowed(1000u, 1u) == 0);

    /* 3. Sub-22 Hz background ticks (1 Hz / 10 Hz) do not reset idle drop */
    nuwa_ltpo_init(&st, 0u);
    assert(nuwa_ltpo_note_touch(&st, t) == NUWA_LTPO_DIV_120HZ);
    assert(nuwa_ltpo_eval_idle(&st, t + 5000000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_30HZ);
    assert(nuwa_ltpo_note_flip(&st, t + 5100000000ULL) == NUWA_LTPO_DIV_30HZ);
    assert(nuwa_ltpo_note_flip(&st, t + 5200000000ULL) == NUWA_LTPO_DIV_30HZ);

    /* 4. 30 fps video (33.3 ms) locks 60 Hz (div=2) */
    uint64_t tv = t + 6000000000ULL;
    for (unsigned i = 0; i < 6u; ++i) {
        tv += 33333333ULL;
        (void)nuwa_ltpo_note_flip(&st, tv);
    }
    assert(st.cur_div == NUWA_LTPO_DIV_60HZ);

    /* 5. Fast scroll (>= 40 FPS, 3 consecutive flips) snaps back to 120 Hz */
    tv += 10000000ULL;
    (void)nuwa_ltpo_note_flip(&st, tv);
    tv += 8300000ULL;
    (void)nuwa_ltpo_note_flip(&st, tv);
    tv += 8300000ULL;
    (void)nuwa_ltpo_note_flip(&st, tv);
    tv += 8300000ULL;
    assert(nuwa_ltpo_note_flip(&st, tv) == NUWA_LTPO_DIV_120HZ);

    /* 6. Instant touch wake & hw_paused / sleep guard */
    assert(nuwa_ltpo_eval_idle(&st, tv + 6000000000ULL, 1000u, 0u) == NUWA_LTPO_DIV_30HZ);
    st.hw_paused = 1u;
    assert(nuwa_ltpo_eval_idle(&st, tv + 7000000000ULL, 1000u, 0u) == 0u);
    st.hw_paused = 0u;
    assert(nuwa_ltpo_eval_idle(&st, tv + 7000000000ULL, 1000u, 1u) == 0u);
    assert(nuwa_ltpo_note_touch(&st, tv + 7100000000ULL) == NUWA_LTPO_DIV_120HZ);

    /* 7. Latch timeout scaling */
    assert(nuwa_ltpo_latch_timeout_ms(1u) == 50u);
    assert(nuwa_ltpo_latch_timeout_ms(2u) == 50u);
    assert(nuwa_ltpo_latch_timeout_ms(4u) == 60u);
    assert(nuwa_ltpo_latch_timeout_ms(12u) == 180u);

    /* 8. 20,000-step randomized fuzz invariant check */
    uint32_t rng = 0x51a7c3d9u;
    uint64_t now = 10000000000ULL;
    nuwa_ltpo_init(&st, 1u);
    for (unsigned i = 0; i < 20000u; ++i) {
        const uint32_t r = xorshift32(&rng);
        now += (uint64_t)((r % 3000u) + 1u) * 1000000ULL;
        const uint32_t dbv = (r >> 12) & 0xfffu;
        const uint32_t sleeping = ((r >> 24) & 0xfu) == 0u ? 1u : 0u;
        st.hw_paused = ((r >> 28) & 0x7u) == 0u ? 1u : 0u;
        const uint32_t act = r % 3u;
        uint32_t div = 1u;
        if (act == 0u) {
            div = nuwa_ltpo_note_flip(&st, now);
            assert(div == 1u || div == 2u || div == 4u || div == 12u);
        } else if (act == 1u) {
            div = nuwa_ltpo_note_touch(&st, now);
            assert(div == 1u);
        } else {
            div = nuwa_ltpo_eval_idle(&st, now, dbv, sleeping);
            if (sleeping || st.hw_paused) {
                assert(div == 0u);
            } else {
                assert(div == 1u || div == 2u || div == 4u || div == 12u);
                if (dbv <= NUWA_LTPO_EM16_MAX_DBV) assert(div != NUWA_LTPO_DIV_10HZ);
            }
        }
    }
    printf("TEST_NUWA_PANEL_LTPO PASS (20000 fuzz steps)\n");
    return 0;
}

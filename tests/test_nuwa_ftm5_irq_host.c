/* Host unit test for NuwaFtm5Core.h IRQ guard and raw coordinate packing. */
#include <assert.h>
#include <stdio.h>
#include "NuwaFtm5Core.h"

int main(void) {
    struct nuwa_ftm5_irq_guard g;
    nuwa_ftm5_irq_guard_reset(&g);
    uint64_t t = 1000000000ULL;

    /* Normal event or IRQ deasserted -> REARM */
    assert(nuwa_ftm5_irq_guard_step(&g, 1, 0, t) == NUWA_FTM5_IRQ_REARM);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 0, t) == NUWA_FTM5_IRQ_REARM);

    /* 1..3 empty low wakes -> BACKOFF */
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    /* 4th -> RECOVER, enters 2s cooldown */
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_RECOVER);
    assert(g.total_recoveries == 1u);

    /* Within cooldown -> BACKOFF */
    for (int i = 0; i < 5; ++i) {
        assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t + 100000000ULL) == NUWA_FTM5_IRQ_BACKOFF);
    }
    /* After cooldown -> 2nd RECOVER */
    t += 3000000000ULL;
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_RECOVER);
    /* After cooldown -> 3rd fail trips FALLBACK_POLL */
    t += 3000000000ULL;
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_BACKOFF);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 1, t) == NUWA_FTM5_IRQ_FALLBACK_POLL);
    assert(g.irq_tripped == 1u);
    assert(nuwa_ftm5_irq_guard_step(&g, 1, 0, t) == NUWA_FTM5_IRQ_FALLBACK_POLL);

    nuwa_ftm5_irq_guard_reset(&g);
    assert(g.irq_tripped == 0u);
    assert(nuwa_ftm5_irq_guard_step(&g, 0, 0, t) == NUWA_FTM5_IRQ_REARM);

    /* Test raw coordinate packing with letterbox active */
    struct nuwa_ftm5_state st;
    nuwa_ftm5_init(&st, 1, 0, 0);
    nuwa_ftm5_set_letterbox(&st, 1440, 3116);
    /* Touch at center (7200, 16000) in super-res 14400x32000 */
    uint8_t ev[8] = {0x10, 0x01, 0x20, 0x1c, 0x80, 0x3e, 0x00, 0x00};
    int need_reset = 0;
    assert(nuwa_ftm5_process_event(&st, ev, &need_reset) == 1);
    assert(need_reset == 0);
    int ids[4], xs[4], ys[4];
    unsigned n = nuwa_ftm5_pack_raw(&st, ids, xs, ys, 4);
    assert(n == 1 && ids[0] == 1);
    assert(xs[0] >= 718 && xs[0] <= 721);
    assert(ys[0] >= 1598 && ys[0] <= 1601);

    printf("TEST_NUWA_FTM5_IRQ PASS\n");
    return 0;
}

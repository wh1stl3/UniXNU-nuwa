/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/NuwaBootTimingCore.h"

int main(void) {
    struct nuwa_bt_table t;
    memset(&t, 0, sizeof(t));
    t.cntfrq = 19200000ULL; /* SM8550 QTimer 19.2 MHz */
    t.epoch_cntpct = 19200000ULL * 5ULL; /* 5.0s pre-XNU */

    /* 1. Ticks to ms & 0.1s rounding */
    assert(nuwa_bt_ticks_to_ms(19200000ULL, 19200000ULL) == 1000ULL);
    assert(nuwa_bt_ticks_to_ms(19200000ULL * 100ULL, 19200000ULL) == 100000ULL);
    assert(nuwa_bt_ticks_to_ms(100ULL, 0ULL) == 0ULL);

    uint64_t s = 0, f = 0;
    nuwa_bt_ms_to_ds(1249ULL, &s, &f);
    assert(s == 1u && f == 2u);
    nuwa_bt_ms_to_ds(1250ULL, &s, &f);
    assert(s == 1u && f == 3u);
    nuwa_bt_ms_to_ds(1999ULL, &s, &f);
    assert(s == 2u && f == 0u);

    /* 2. Record Stage 1 + Stage 2 + overflow safety */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 18ULL, NUWA_BT_PHASE_STAGE1, 0u, "ufs_ready"));
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 30ULL, NUWA_BT_PHASE_STAGE1, 1u, "handoff"));
    assert(t.handoff_idx == 2u);
    /* Late S1 daemon after handoff must NOT overwrite stage1_bar */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 33ULL, NUWA_BT_PHASE_STAGE1, 0u, "exec:trustd"));
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 40ULL, NUWA_BT_PHASE_STAGE2, 0u, "first_swap"));
    /* Lazy installd after first_swap must NOT inflate stage2_logo */
    assert(nuwa_bt_record(&t, t.epoch_cntpct + 19200000ULL * 65ULL, NUWA_BT_PHASE_STAGE2, 0u, "exec:installd"));

    char buf[4096];
    int n = nuwa_bt_format_table(&t, buf, sizeof(buf));
    assert(n > 0 && (size_t)n < sizeof(buf));
    assert(strstr(buf, "stage1_bar=35.0s") != NULL);
    assert(strstr(buf, "stage2_logo=10.0s") != NULL);

    for (uint32_t i = 0; i < NUWA_BT_MAX_SLOTS + 10u; ++i) {
        (void)nuwa_bt_record(&t, t.epoch_cntpct + i * 1000ULL, NUWA_BT_PHASE_STAGE2, 0u, "overflow_check");
    }
    assert(t.count == NUWA_BT_MAX_SLOTS);

    /* 3. .addon-digest FNV-1a determinism & mutation sensitivity */
    const char a[] = "NGPUADD2-sample-payload";
    const char b[] = "NGPUADD2-sample-payloae";
    uint64_t ha1 = nuwa_addon_fnv1a64(0ULL, a, sizeof(a) - 1u);
    uint64_t ha2 = nuwa_addon_fnv1a64(0ULL, a, sizeof(a) - 1u);
    uint64_t hb = nuwa_addon_fnv1a64(0ULL, b, sizeof(b) - 1u);
    assert(ha1 == ha2 && ha1 != hb && ha1 != 0ULL);

    printf("PASS test_nuwa_boot_timing_host\n");
    return 0;
}

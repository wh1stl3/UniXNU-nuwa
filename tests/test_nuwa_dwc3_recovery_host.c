/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaDwc3RecoveryCore.h (#34). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaDwc3RecoveryCore.h"

int main(void) {
    struct nuwa_dwc3_recovery_state st;
    const uint64_t sec = 1000000000ULL;

    /* 1. Configured idle: zero false triggers. */
    nuwa_dwc3_recovery_init(&st, 10ULL * sec);
    assert(nuwa_dwc3_recovery_eval(&st, 100ULL * sec, true, true, false, 0u, 5u, 1u) == NUWA_DWC3_REC_NONE);
    assert(st.l1_total == 0u && st.l2_total == 0u && st.recoveries_ok == 0u);

    /* 2. Unplugged or suspended: zero false triggers even after long idle. */
    assert(nuwa_dwc3_recovery_eval(&st, 200ULL * sec, false, false, false, 2u, 1u, 2u) == NUWA_DWC3_REC_NONE);
    assert(nuwa_dwc3_recovery_eval(&st, 300ULL * sec, true, false, true, 2u, 1u, 2u) == NUWA_DWC3_REC_NONE);
    assert(st.l1_total == 0u && st.l2_total == 0u);

    /* 3. No enumeration activity yet: zero false triggers. */
    nuwa_dwc3_recovery_init(&st, 1ULL * sec);
    assert(nuwa_dwc3_recovery_eval(&st, 20ULL * sec, true, false, false, 0u, 0u, 0u) == NUWA_DWC3_REC_NONE);
    assert(st.l1_total == 0u && st.l2_total == 0u);

    /* 4. Active enum stall: L1 x2 -> L2 x2 -> exhausted cap. */
    nuwa_dwc3_recovery_init(&st, 0ULL);
    assert(nuwa_dwc3_recovery_eval(&st, 1ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_NONE);
    assert(nuwa_dwc3_recovery_eval(&st, 2ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_NONE);
    /* 3 s elapsed -> L1 #1 */
    assert(nuwa_dwc3_recovery_eval(&st, 3ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_L1_SOFT_RECONN);
    assert(st.l1_total == 1u && st.l2_total == 0u);
    /* Within 5 s cooldown -> NONE */
    assert(nuwa_dwc3_recovery_eval(&st, 7ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_NONE);
    /* After cooldown -> L1 #2 */
    assert(nuwa_dwc3_recovery_eval(&st, 8ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_L1_SOFT_RECONN);
    assert(st.l1_total == 2u && st.l2_total == 0u);
    /* Escalate to L2 #1 */
    assert(nuwa_dwc3_recovery_eval(&st, 13ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_L2_REINIT_CTRL);
    assert(st.l1_total == 2u && st.l2_total == 1u);
    /* Escalate to L2 #2 */
    assert(nuwa_dwc3_recovery_eval(&st, 18ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_L2_REINIT_CTRL);
    assert(st.l1_total == 2u && st.l2_total == 2u);
    /* Budget exhausted -> capped at NONE */
    assert(nuwa_dwc3_recovery_eval(&st, 23ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_NONE);
    assert(st.exhausted == true);
    assert(nuwa_dwc3_recovery_eval(&st, 60ULL * sec, true, false, false, 0u, 1u, 1u) == NUWA_DWC3_REC_NONE);

    /* 5. Configured recovery resets attempt counters and records recoveries_ok++. */
    assert(nuwa_dwc3_recovery_eval(&st, 61ULL * sec, true, true, false, 0u, 5u, 1u) == NUWA_DWC3_REC_NONE);
    assert(st.recoveries_ok == 1u);
    assert(st.l1_attempts == 0u && st.l2_attempts == 0u && st.exhausted == false);

    printf("test_nuwa_dwc3_recovery_host: PASS\n");
    return 0;
}

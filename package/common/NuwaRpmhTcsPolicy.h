/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 policy helper for RPMh shared TCS reclaim timeout safety (#63).
 * Prevents calling qcom_rpmh_finish() and releasing AppsSmmuLock while the
 * hardware TCS is still busy after a 200 ms wait timeout. */
#ifndef NUWA_RPMH_TCS_POLICY_H
#define NUWA_RPMH_TCS_POLICY_H

#include <stdint.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_MEM_BCM_TIMEOUT_NS  200000000ULL   /* 200 ms TCS reclaim timeout */
#define NUWA_MEM_BCM_WARN_GAP_NS 1000000000ULL  /* 1 s rate limit for busy warnings */

enum nuwa_tcs_reclaim_action {
    NUWA_TCS_RECLAIM_WAIT                 = 0,
    NUWA_TCS_RECLAIM_FINISH_OK            = 1,
    NUWA_TCS_RECLAIM_FINISH_TIMEOUT_IDLE  = 2,
    NUWA_TCS_RECLAIM_STILL_BUSY_KEEP_LOCK = 3,
};

static inline enum nuwa_tcs_reclaim_action
nuwa_mem_bcm_reclaim_decide(bool completed,
                            uint64_t elapsed_ns,
                            uint32_t tcs_status_reg,
                            uint64_t last_warn_ns,
                            uint64_t now_ns,
                            bool *should_warn)
{
    if (should_warn) *should_warn = false;
    if (completed) {
        return NUWA_TCS_RECLAIM_FINISH_OK;
    }
    if (elapsed_ns < NUWA_MEM_BCM_TIMEOUT_NS) {
        return NUWA_TCS_RECLAIM_WAIT;
    }
    /* Hardware TCS status bit 0 == 1 means controller is truly idle. */
    if ((tcs_status_reg & 1u) != 0u) {
        if (should_warn) *should_warn = true;
        return NUWA_TCS_RECLAIM_FINISH_TIMEOUT_IDLE;
    }
    if (should_warn) {
        if (last_warn_ns == 0ULL || (now_ns >= last_warn_ns && (now_ns - last_warn_ns) >= NUWA_MEM_BCM_WARN_GAP_NS)) {
            *should_warn = true;
        }
    }
    return NUWA_TCS_RECLAIM_STILL_BUSY_KEEP_LOCK;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_RPMH_TCS_POLICY_H */

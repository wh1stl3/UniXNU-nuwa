/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C policy helper for 2-strike background app CPUMON governance (#32).
 * Shared by documentation/logic validation and host ASan+UBSan unit tests.
 * No kernel headers required. */
#ifndef NUWA_CPUMON_POLICY_H
#define NUWA_CPUMON_POLICY_H

#include <stdint.h>

/* Free bit in XNU xnu-11417 task->rusage_cpu_flags (0x01..0x10 are used). */
#define NUWA_RUSECPU_FLAG_PERTHR_LIMIT 0x08u
#define NUWA_RUSECPU_FLAG_FATAL_CPUMON 0x10u
#define NUWA_RUSECPU_FLAG_BG_STRIKE1   0x20u

#define NUWA_BG_CPUMON_STRIKE2_PCT      75u
#define NUWA_BG_CPUMON_STRIKE2_SECS     60u

enum nuwa_cpumon_action {
    NUWA_CPUMON_PASS_THROUGH = 0,     /* Leave existing non-fatal or native fatal behavior untouched */
    NUWA_CPUMON_ARM_STRIKE2  = 1,     /* Strike 1: arm 75%/60s fatal watch + set BG_STRIKE1 */
    NUWA_CPUMON_CANCEL_KILL  = 2,     /* Strike 2 cancelled (returned to foreground/control/audio/disabled) */
    NUWA_CPUMON_FATAL_KILL   = 3,     /* Strike 2 confirmed: clear BG_STRIKE1 and terminate */
};

typedef struct {
    int enabled;          /* boot-arg nuwa-bg-cpumon (default 1) */
    int is_app;           /* task_is_app(task) */
    int is_platform;      /* task_get_platform_binary(task) */
    int is_fg_or_control; /* tep_role == TASK_FOREGROUND_APPLICATION || TASK_CONTROL_APPLICATION */
    int audio_active;     /* global audio_active */
    uint8_t flags;        /* task->rusage_cpu_flags */
} NuwaCpumonInput;

typedef struct {
    enum nuwa_cpumon_action action;
    uint8_t clear_flags;
    uint8_t set_flags;
    uint8_t target_pct;
    uint64_t target_secs;
} NuwaCpumonDecision;

static inline int nuwa_cpumon_is_eligible_bg_app(const NuwaCpumonInput *in) {
    if (!in) return 0;
    return in->enabled != 0 &&
           in->is_app != 0 &&
           in->is_platform == 0 &&
           in->is_fg_or_control == 0 &&
           in->audio_active == 0;
}

static inline NuwaCpumonDecision nuwa_cpumon_eval(const NuwaCpumonInput *in) {
    NuwaCpumonDecision d = { NUWA_CPUMON_PASS_THROUGH, 0u, 0u, 0u, 0ULL };
    if (!in) return d;

    const int is_fatal = (in->flags & NUWA_RUSECPU_FLAG_FATAL_CPUMON) != 0u;
    const int is_strike1 = (in->flags & NUWA_RUSECPU_FLAG_BG_STRIKE1) != 0u;

    if (is_fatal && is_strike1) {
        d.clear_flags = (uint8_t)NUWA_RUSECPU_FLAG_BG_STRIKE1;
        if (nuwa_cpumon_is_eligible_bg_app(in)) {
            d.action = NUWA_CPUMON_FATAL_KILL;
        } else {
            d.action = NUWA_CPUMON_CANCEL_KILL;
        }
        return d;
    }

    if (!is_fatal && nuwa_cpumon_is_eligible_bg_app(in)) {
        d.action = NUWA_CPUMON_ARM_STRIKE2;
        d.set_flags = (uint8_t)(NUWA_RUSECPU_FLAG_PERTHR_LIMIT |
                                NUWA_RUSECPU_FLAG_FATAL_CPUMON |
                                NUWA_RUSECPU_FLAG_BG_STRIKE1);
        d.target_pct = (uint8_t)NUWA_BG_CPUMON_STRIKE2_PCT;
        d.target_secs = (uint64_t)NUWA_BG_CPUMON_STRIKE2_SECS;
        return d;
    }

    return d;
}

#endif /* NUWA_CPUMON_POLICY_H */

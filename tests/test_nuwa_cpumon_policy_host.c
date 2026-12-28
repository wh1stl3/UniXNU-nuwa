/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaCpumonPolicy.h (#32). */
#include <assert.h>
#include <stdio.h>
#include "../package/NuwaCpumonPolicy.h"

int main(void) {
    /* Null safety */
    assert(nuwa_cpumon_is_eligible_bg_app(NULL) == 0);
    assert(nuwa_cpumon_eval(NULL).action == NUWA_CPUMON_PASS_THROUGH);

    /* Daemon (not an app) never triggers */
    {
        NuwaCpumonInput in = {1, 0, 0, 0, 0, 0};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
    }
    /* Apple platform binary app never triggers */
    {
        NuwaCpumonInput in = {1, 1, 1, 0, 0, 0};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
    }
    /* Foreground / control app never triggers */
    {
        NuwaCpumonInput in = {1, 1, 0, 1, 0, 0};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
    }
    /* Audio active suppresses both strike 1 and strike 2 */
    {
        NuwaCpumonInput in = {1, 1, 0, 0, 1, 0};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
        in.flags = (uint8_t)(NUWA_RUSECPU_FLAG_FATAL_CPUMON | NUWA_RUSECPU_FLAG_BG_STRIKE1);
        NuwaCpumonDecision d = nuwa_cpumon_eval(&in);
        assert(d.action == NUWA_CPUMON_CANCEL_KILL);
        assert(d.clear_flags == NUWA_RUSECPU_FLAG_BG_STRIKE1);
    }
    /* Boot-arg disabled suppresses strike 1 and cancels strike 2 */
    {
        NuwaCpumonInput in = {0, 1, 0, 0, 0, 0};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
        in.flags = (uint8_t)(NUWA_RUSECPU_FLAG_FATAL_CPUMON | NUWA_RUSECPU_FLAG_BG_STRIKE1);
        NuwaCpumonDecision d = nuwa_cpumon_eval(&in);
        assert(d.action == NUWA_CPUMON_CANCEL_KILL);
        assert(d.clear_flags == NUWA_RUSECPU_FLAG_BG_STRIKE1);
    }
    /* Third-party background app: strike 1 arms 75% / 60s */
    {
        NuwaCpumonInput in = {1, 1, 0, 0, 0, 0};
        NuwaCpumonDecision d = nuwa_cpumon_eval(&in);
        assert(d.action == NUWA_CPUMON_ARM_STRIKE2);
        assert(d.target_pct == 75u);
        assert(d.target_secs == 60u);
        assert((d.set_flags & NUWA_RUSECPU_FLAG_PERTHR_LIMIT) != 0u);
        assert((d.set_flags & NUWA_RUSECPU_FLAG_FATAL_CPUMON) != 0u);
        assert((d.set_flags & NUWA_RUSECPU_FLAG_BG_STRIKE1) != 0u);
    }
    /* Strike 2 while still backgrounded -> fatal kill and clear strike1 bit */
    {
        NuwaCpumonInput in = {1, 1, 0, 0, 0,
                              (uint8_t)(NUWA_RUSECPU_FLAG_FATAL_CPUMON | NUWA_RUSECPU_FLAG_BG_STRIKE1)};
        NuwaCpumonDecision d = nuwa_cpumon_eval(&in);
        assert(d.action == NUWA_CPUMON_FATAL_KILL);
        assert(d.clear_flags == NUWA_RUSECPU_FLAG_BG_STRIKE1);
    }
    /* Strike 2 after returning to foreground -> cancel kill */
    {
        NuwaCpumonInput in = {1, 1, 0, 1, 0,
                              (uint8_t)(NUWA_RUSECPU_FLAG_FATAL_CPUMON | NUWA_RUSECPU_FLAG_BG_STRIKE1)};
        NuwaCpumonDecision d = nuwa_cpumon_eval(&in);
        assert(d.action == NUWA_CPUMON_CANCEL_KILL);
        assert(d.clear_flags == NUWA_RUSECPU_FLAG_BG_STRIKE1);
    }
    /* Native fatal CPUMON without BG_STRIKE1 passes straight through */
    {
        NuwaCpumonInput in = {1, 1, 0, 0, 0, NUWA_RUSECPU_FLAG_FATAL_CPUMON};
        assert(nuwa_cpumon_eval(&in).action == NUWA_CPUMON_PASS_THROUGH);
    }

    puts("TEST_NUWA_CPUMON_POLICY PASS");
    return 0;
}

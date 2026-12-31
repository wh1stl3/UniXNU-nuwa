/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 guard policy for Adreno 740 dark-screen zero-bandwidth voting (#28).
 *
 * Voting bw_idx=0 ({1, 1, 0}) sends CN0=0 / SH0=0 / MC0=0 to RPMh via GMU HFI.
 * While background GPU submits or preemption bursts (ringMmioIfpc) can still
 * wake GX during screen-off, dropping CN0/DDR votes to zero can hang CPU 0 on
 * AHB/NoC access while all SPIs are parked on CPU 0 and CPUs 1..7 are in PSCI
 * mode=2, causing a silent 30 s Gunyah WDT warm reset (PON wr=c4).
 *
 * Keep zero-BW voting disabled by default (boot-arg gpu-zero-bw=0). Even when
 * explicitly opted in, require disp_on==0, ifpc_active==1, zero in-flight
 * submits/preempts, cur_level==1, and busy_pct<=20. */
#ifndef NUWA_GPU_DARK_POLICY_H
#define NUWA_GPU_DARK_POLICY_H

#include <stdint.h>

static inline int nuwa_gpu_dark_should_zero_bw(
    int allow_zero_bw,
    int disp_on,
    int ifpc_active,
    uint32_t in_flight_submits,
    uint32_t preempt_depth,
    unsigned cur_level,
    uint32_t busy_pct)
{
    if (!allow_zero_bw) return 0;
    if (disp_on) return 0;
    if (!ifpc_active) return 0;
    if (in_flight_submits != 0u) return 0;
    if (preempt_depth != 0u) return 0;
    if (cur_level != 1u) return 0;
    if (busy_pct > 20u) return 0;
    return 1;
}

#endif /* NUWA_GPU_DARK_POLICY_H */

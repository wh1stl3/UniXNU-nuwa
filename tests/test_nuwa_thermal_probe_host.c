/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../package/ThermalProbe.h"
#include "../package/ThermalLevel.h"

int main(void) {
    /* Normal positive and negative temperatures (tenths of C in 12-bit signed) */
    assert(thermal_status_mc(0x000u) == 0);
    assert(thermal_status_mc(0x1f4u) == 50000);   /* +50.0 C */
    assert(thermal_status_mc(0xfffu) == -100);    /* -0.1 C */
    assert(thermal_status_mc(0xe70u) == -40000);  /* -40.0 C lower bound */
    assert(thermal_status_mc(0x5dcu) == 150000);  /* +150.0 C upper bound */

    /* Out-of-range bogus 12-bit signed values must return THERMAL_NONE */
    assert(thermal_status_mc(0x800u) == THERMAL_NONE); /* -204.8 C */
    assert(thermal_status_mc(0xe6fu) == THERMAL_NONE); /* -40.1 C */
    assert(thermal_status_mc(0x5ddu) == THERMAL_NONE); /* +150.1 C */
    assert(thermal_status_mc(0x7ffu) == THERMAL_NONE); /* +204.7 C */

    /* thermal_pick skips invalid bogus readings even when VALID bit is set */
    uint32_t bogus_then_ok[3] = { THERMAL_STATUS_VALID | 0x800u, THERMAL_STATUS_VALID | 0x190u, 0u };
    int32_t out = 0;
    assert(thermal_pick(bogus_then_ok, 3u, &out) == 1 && out == 40000);

    uint32_t all_bogus_same[3] = { 0x800u, 0x800u, 0x800u };
    assert(thermal_pick(all_bogus_same, 3u, &out) == 0);

    uint32_t agreed_ok[3] = { 0x12cu, 0x1c2u, 0x1c2u };
    assert(thermal_pick(agreed_ok, 3u, &out) == 1 && out == 45000);

    /* Repeated raw zeros without VALID bit must be rejected */
    uint32_t dead_zeros[3] = { 0u, 0u, 0u };
    assert(thermal_pick(dead_zeros, 3u, &out) == 0);

    /* Once SoC enters critical sleeping, THERMAL_NONE must NOT clear sleeping */
    struct thermal_level_state tls;
    struct thermal_level_ext_state ext;
    thermal_level_init(&tls);
    thermal_level_ext_init(&ext);
    int32_t hot_groups[THERMAL_GROUPS];
    for (unsigned g = 0; g < THERMAL_GROUPS; ++g) hot_groups[g] = THERMAL_NONE;
    hot_groups[THERMAL_GROUP_CPU_D2] = THERMAL_LEVEL_SOC_CRIT_MC + 1000;
    struct thermal_level_ext_input in1 = { THERMAL_NONE, -1, 1000000000ull };
    (void)thermal_level_step_multi(&tls, &ext, hot_groups, 1, 1u, &in1);
    in1.now_ns = 1000000000ull + THERMAL_LEVEL_CRIT_HOLD_NS + 1ull;
    assert(thermal_level_step_multi(&tls, &ext, hot_groups, 1, 2u, &in1) == THERMAL_LEVEL_SLEEPING);
    assert(ext.sleeping == 1u);
    int32_t none_groups[THERMAL_GROUPS];
    for (unsigned g = 0; g < THERMAL_GROUPS; ++g) none_groups[g] = THERMAL_NONE;
    in1.now_ns += 1000000000ull;
    assert(thermal_level_step_multi(&tls, &ext, none_groups, 0, 2u, &in1) == THERMAL_LEVEL_SLEEPING);
    assert(ext.sleeping == 1u);
    /* Valid cool reading clears sleeping */
    int32_t cool_groups[THERMAL_GROUPS];
    for (unsigned g = 0; g < THERMAL_GROUPS; ++g) cool_groups[g] = 45000;
    in1.now_ns += 1000000000ull;
    (void)thermal_level_step_multi(&tls, &ext, cool_groups, 1, 3u, &in1);
    assert(ext.sleeping == 0u);

    /* #62 Bug 7: pubglite55-aligned CPU (80/86/100 C), GPU (76/82/100 C), and BmThermalLevel exclusion */
    assert(thermal_level_cpu_trips[0].mc == 80000 && thermal_level_cpu_trips[1].mc == 86000 && thermal_level_cpu_trips[2].mc == 100000);
    assert(thermal_level_gpu_trips[0].mc == 76000 && thermal_level_gpu_trips[1].mc == 82000 && thermal_level_gpu_trips[2].mc == 100000);
    thermal_level_init(&tls);
    thermal_level_ext_init(&ext);
    struct thermal_level_ext_input chg_hot = { 35000, 15, 2000000000ull };
    assert(thermal_level_step_multi(&tls, &ext, cool_groups, 1, 4u, &chg_hot) == THERMAL_LEVEL_NOMINAL);
    assert(ext.reading[THERMAL_LEVEL_EXT_CHG] == 15);
    /* Battery 47 C critical redline still triggers SLEEPING after hold */
    struct thermal_level_ext_input bat_crit = { 47500, 0, 3000000000ull };
    (void)thermal_level_step_multi(&tls, &ext, cool_groups, 1, 5u, &bat_crit);
    bat_crit.now_ns += THERMAL_LEVEL_CRIT_HOLD_NS + 1ull;
    assert(thermal_level_step_multi(&tls, &ext, cool_groups, 1, 6u, &bat_crit) == THERMAL_LEVEL_SLEEPING);

    /* Wave 4 (#60 D7): wake sequence check prevents lost display-on wakeup. */
    assert(thermal_wake_should_skip_block(1u, 1u, 1, 0) == 0);
    assert(thermal_wake_should_skip_block(1u, 2u, 0, 1) == 1);
    assert(thermal_wake_should_skip_block(1u, 1u, 1, 1) == 1);

    printf("PASS test_nuwa_thermal_probe_host\n");
    return 0;
}

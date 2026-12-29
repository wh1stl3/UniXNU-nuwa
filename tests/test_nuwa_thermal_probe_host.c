/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "../package/ThermalProbe.h"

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

    printf("PASS test_nuwa_thermal_probe_host\n");
    return 0;
}

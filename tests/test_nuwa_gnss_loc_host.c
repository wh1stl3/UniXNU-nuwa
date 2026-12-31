/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for #22 QMI LOC GNSS on-demand lease FSM & redacted codec. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "baseband/NuwaBasebandLoc.h"

int main(void) {
    /* TLV 0x10 ("AFW") + TLV 0x11 (clientType=1 LE u32) check. */
    uint8_t buf[64];
    const size_t n = nuwa_loc_build_reg_events(buf, sizeof(buf), 7u,
                                               NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT);
    assert(n == 7u + 11u + 6u + 7u);
    assert(buf[0] == 0x00u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_REG_EVENTS_REQ);
    assert(buf[18] == 0x10u && buf[21] == 'A' && buf[22] == 'F' && buf[23] == 'W');
    assert(buf[24] == 0x11u && nuwa_loc_rd16(buf + 25u) == 4u && nuwa_loc_rd32(buf + 27u) == 1u);

    /* Basic fallback packet (no AFW TLVs). */
    const size_t nb = nuwa_loc_build_reg_events_basic(buf, sizeof(buf), 8u, NUWA_QMI_LOC_EVENT_POS_BIT);
    assert(nb == 7u + 11u);

    /* FSM lifecycle: OFF -> WAIT_REG -> AFW err fallback -> BASIC ok -> OP_MODE -> START -> RUNNING -> dark STOP. */
    struct nuwa_gnss_fsm f;
    nuwa_gnss_fsm_init(&f);
    assert(nuwa_gnss_fsm_set_lease(&f, 1u) == NUWA_GNSS_ACT_NONE); /* svc not ready */
    f.svc_ready = 1u;
    f.state = NUWA_GNSS_OFF;
    assert(nuwa_gnss_fsm_set_lease(&f, 1u) == NUWA_GNSS_ACT_REG_AFW);
    assert(f.state == NUWA_GNSS_WAIT_REG);
    assert(nuwa_gnss_fsm_on_resp(&f, NUWA_QMI_LOC_REG_EVENTS_REQ, 48u) == NUWA_GNSS_ACT_REG_BASIC);
    assert(f.afw_fallback == 1u && f.reg_err == 48u);
    assert(nuwa_gnss_fsm_on_resp(&f, NUWA_QMI_LOC_REG_EVENTS_REQ, 0u) == NUWA_GNSS_ACT_OP_MODE);
    assert(f.state == NUWA_GNSS_STARTING);
    assert(nuwa_gnss_fsm_on_resp(&f, NUWA_QMI_LOC_SET_OP_MODE_REQ, 0u) == NUWA_GNSS_ACT_START);
    assert(nuwa_gnss_fsm_on_resp(&f, NUWA_QMI_LOC_START_REQ, 0u) == NUWA_GNSS_ACT_NONE);
    assert(f.state == NUWA_GNSS_RUNNING && f.starts == 1u);

    /* Idempotent duplicate start while running must NOT re-emit START. */
    assert(nuwa_gnss_fsm_set_lease(&f, 1u) == NUWA_GNSS_ACT_NONE);

    /* Display off immediately emits STOP so GNSS never blocks deep sleep. */
    assert(nuwa_gnss_fsm_set_display(&f, 0u) == NUWA_GNSS_ACT_STOP);
    assert(f.state == NUWA_GNSS_STOPPING && f.stops == 1u);
    assert(nuwa_gnss_fsm_on_resp(&f, NUWA_QMI_LOC_STOP_REQ, 0u) == NUWA_GNSS_ACT_NONE);
    assert(f.state == NUWA_GNSS_OFF && f.lease_active == 0u);

    puts("TEST_NUWA_GNSS_LOC PASS");
    return 0;
}

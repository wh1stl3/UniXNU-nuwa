/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host unit test (ASan+UBSan) for NuwaChargePolicy.h, ShengBattmgr.{h,c} (uint64_t, 0x70/0xdc/0x62),
 * and NuwaBatteryPolicy.h (charge_inhibited notify) with 20,000-step fuzz. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NuwaBatteryPolicy.h"
#include "NuwaChargePolicy.h"
#include "ShengBattmgr.h"

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void make_resp(uint8_t out[24], uint32_t opcode, uint32_t prop, uint32_t val, int32_t res)
{
    put32(out, SHENG_BATTMGR_OWNER);
    put32(out + 4, SHENG_BATTMGR_TYPE_REQUEST);
    put32(out + 8, opcode);
    put32(out + 12, prop);
    put32(out + 16, val);
    put32(out + 20, (uint32_t)res);
}

static void test_battmgr_64bit_and_0x62_and_bypass(void)
{
    ShengBattmgr b;
    sheng_battmgr_init(&b);
    assert(BmFields > 32 && BmFields <= 64);

    /* Ensure 0x2a (input suspend) is NEVER written */
    sheng_battmgr_set_charge_limit(&b, 80u);
    uint8_t req[SHENG_BATTMGR_REQUEST_BYTES];
    uint32_t n = sheng_battmgr_next(&b, req);
    assert(n == SHENG_BATTMGR_REQUEST_BYTES);
    assert(le32(req + 8) == SHENG_BATTMGR_OP_BOARD_SET);
    assert(le32(req + 16) == SHENG_BATTMGR_SMART_CHG);
    assert(le32(req + 16) != 0x2au);
    assert(le32(req + 20) == ((80u << 16) | SHENG_SMART_CHG_NAV_ENABLE));

    uint8_t resp[24];
    make_resp(resp, SHENG_BATTMGR_OP_BOARD_SET, SHENG_BATTMGR_SMART_CHG, 0u, 0);
    assert(sheng_battmgr_receive(&b, resp, 24) == BmAnswer);
    assert(b.smart_chg_applied_limit == 80u && b.smart_chg_mode == 1u);

    /* Run a full refresh cycle returning SOC=80%, USB online, SDP, VBUS=4800mV, SmartChg=0 -> triggers GLOBAL fallback */
    int saw_smart_chg_get = 0, saw_batt_susp_get = 0, saw_global_fallback = 0;
    for (int step = 0; step < 64; ++step) {
        n = sheng_battmgr_next(&b, req);
        if (!n) break;
        uint32_t op = le32(req + 8), prop = le32(req + 16);
        assert(!(op == SHENG_BATTMGR_OP_BOARD_SET && prop == 0x2au));
        if (op == SHENG_BATTMGR_OP_BOARD_SET && prop == SHENG_BATTMGR_SMART_CHG &&
            le32(req + 20) == ((80u << 16) | SHENG_SMART_CHG_GLOBAL_ENABLE)) {
            saw_global_fallback = 1;
            make_resp(resp, op, prop, 0u, 0);
        } else if (op == SHENG_BATTMGR_OP_BOARD_GET && prop == SHENG_BATTMGR_SMART_CHG) {
            saw_smart_chg_get = 1;
            make_resp(resp, op, prop, 0u, 0); /* NAV returned 0 -> fallback to GLOBAL */
        } else if (op == SHENG_BATTMGR_OP_BOARD_GET && prop == SHENG_BATTMGR_CHG_SUSPEND_BATT) {
            saw_batt_susp_get = 1;
            make_resp(resp, op, prop, 0u, 0);
        } else if (op == SHENG_BATTMGR_OP_USB_GET && prop == 0u) {
            make_resp(resp, op, prop, 1u, 0);
        } else if (op == SHENG_BATTMGR_OP_USB_GET && prop == 1u) {
            make_resp(resp, op, prop, 4800000u, 0);
        } else if (op == SHENG_BATTMGR_OP_USB_GET && (prop == 6u || prop == 7u)) {
            make_resp(resp, op, prop, 1u, 0); /* SDP */
        } else if (op == SHENG_BATTMGR_OP_BATTERY_GET && prop == 4u) {
            make_resp(resp, op, prop, 8000u, 0); /* 80% */
        } else if (op == SHENG_BATTMGR_OP_BATTERY_GET && prop == 0u) {
            make_resp(resp, op, prop, 1u, 0); /* charging */
        } else if (op == SHENG_BATTMGR_OP_BATTERY_GET && prop == 9u) {
            make_resp(resp, op, prop, (uint32_t)(-50000), 0); /* +50mA */
        } else {
            make_resp(resp, op, prop, 0u, 0);
        }
        (void)sheng_battmgr_receive(&b, resp, 24);
    }
    assert(saw_smart_chg_get && saw_batt_susp_get && saw_global_fallback);
    assert(b.smart_chg_mode == 2u);
    assert(sheng_battmgr_mtbf_eligible(&b) == 1); /* Wave 0 BC1.2 0x62 intact! */

    /* Batt suspend 0xdc write + notify */
    b.smart_chg_applied_limit = 0u;
    struct nuwa_battery_notify_state ns;
    nuwa_battery_notify_init(&ns);
    ShengBatterySnapshot snap;
    sheng_battmgr_snapshot(&b, &snap);
    assert(nuwa_battery_should_notify(&ns, &snap, 1, 1000) == 1);
    assert(nuwa_battery_should_notify(&ns, &snap, 1, 2000) == 0); /* steady state 0 Hz */
    b.batt_susp_active = 1u;
    sheng_battmgr_snapshot(&b, &snap);
    assert(snap.charge_inhibited == 1 && snap.charging == 0);
    assert(nuwa_battery_should_notify(&ns, &snap, 1, 3000) == 1);
}

static void test_policy_and_fuzz(void)
{
    NuwaChargePolicyConfig cfg;
    NuwaChargePolicyState st;
    NuwaChargePolicyAction act;
    nuwa_chg_policy_init(&st, &cfg);

    /* Hard redline: <25% or unknown SOC NEVER bypasses even in manual mode */
    cfg.bypass_mode = NUWA_BYPASS_MODE_MANUAL;
    cfg.bypass_floor = 10u; /* clamped to 25 */
    NuwaChargePolicyInput in = {1, 24, 0, 9000, 30, 3000, 6, 80, 82000, 4200};
    nuwa_chg_policy_step(&cfg, &st, &in, &act);
    assert(act.bypass_active == 0u && act.want_batt_suspend == 0u && act.want_smart_chg_limit == 0u);
    in.soc_pct = -1;
    nuwa_chg_policy_step(&cfg, &st, &in, &act);
    assert(act.bypass_active == 0u);

    /* 25..59% uses 0xdc; >=60% uses 0x70 */
    in.soc_pct = 45;
    nuwa_chg_policy_step(&cfg, &st, &in, &act);
    assert(act.bypass_active == 1u && act.want_batt_suspend == 1u && act.want_smart_chg_limit == 0u);
    in.soc_pct = 75;
    nuwa_chg_policy_step(&cfg, &st, &in, &act);
    assert(act.bypass_active == 1u && act.want_smart_chg_limit == 60u && act.want_batt_suspend == 0u);

    /* 20,000-step fuzz checking all safety invariants */
    nuwa_chg_policy_init(&st, &cfg);
    uint32_t rng = 0x12345678u;
    for (int i = 0; i < 20000; ++i) {
        rng = rng * 1664525u + 1013904223u;
        cfg.bypass_mode = rng % 3u;
        cfg.limit_soc = (rng >> 8) % 2u ? (60u + ((rng >> 9) % 36u)) : 0u;
        cfg.bypass_floor = ((rng >> 16) % 90u);
        in.usb_online = (int)((rng >> 2) & 1u);
        in.soc_pct = (int)((rng >> 3) % 110u) - 5;
        in.panel_dark = (int)((rng >> 10) & 1u);
        in.vbus_mv = (int)(((rng >> 11) % 3u) ? 9000u : 5000u);
        in.adapter_watts = in.vbus_mv >= 7000 ? 30 : 5;
        in.usb_max_ma = in.vbus_mv >= 7000 ? 3000 : 500;
        in.port_type = in.vbus_mv >= 7000 ? 6 : 1;
        in.gpu_busy_pct = (int)((rng >> 20) % 101u);
        in.max_soc_mc = 40000 + (int)((rng >> 22) % 55000u);
        in.batt_temp_x100 = 2500 + (int)((rng >> 25) % 2200u);
        nuwa_chg_policy_step(&cfg, &st, &in, &act);
        if (!in.usb_online || in.soc_pct < 25 || (cfg.bypass_mode == NUWA_BYPASS_MODE_AUTO_GAME && in.panel_dark)) {
            assert(act.bypass_active == 0u);
        }
        if (in.soc_pct < 25) {
            assert(act.want_batt_suspend == 0u && act.want_smart_chg_limit == 0u);
        }
    }
}

int main(void)
{
    test_battmgr_64bit_and_0x62_and_bypass();
    test_policy_and_fuzz();
    /* AppleSmartBattery helper coverage (#32) */
    assert(sheng_battmgr_max_capacity_percent(0, 4820) == 0);
    assert(sheng_battmgr_max_capacity_percent(4820, 0) == 0);
    assert(sheng_battmgr_max_capacity_percent(5000, 4820) == 100);
    assert(sheng_battmgr_max_capacity_percent(1, 4820) == 1);
    assert(sheng_battmgr_max_capacity_percent(4338, 4820) == 90);
    assert(sheng_battmgr_max_capacity_percent(4363, 4820) == 91);
    assert(strcmp(sheng_battmgr_adapter_description(0xe000400au), "pd charger") == 0);
    assert(strcmp(sheng_battmgr_adapter_description(0xe0004004u), "usb charger") == 0);
    assert(strcmp(sheng_battmgr_adapter_description(0xe0004003u), "usb host") == 0);
    assert(strcmp(sheng_battmgr_adapter_description(0u), "unknown") == 0);
    printf("TEST_NUWA_CHARGE_POLICY PASS\n");
    return 0;
}

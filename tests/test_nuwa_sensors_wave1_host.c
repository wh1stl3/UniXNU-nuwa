/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "power/NuwaRestPolicy.h"
#include "sensors/NuwaProxHidPolicy.h"
#include "sensors/NuwaSensorsHid.h"
#include "sensors/NuwaSensorSleepPolicy.h"
#include "sensors/SensorsSsc.h"

static void test_sleep_policy_screen_cycle(void) {
    NuwaSensorSleepState st;
    NuwaSensorSleepActions act;

    nuwa_sns_sleep_init(&st, 1);
    st.q190_up = 1;
    st.found_mask = NUWA_SNS_ALL_MASK;

    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.desired_mask == NUWA_SNS_NON_WAKE_MASK);
    assert(act.enable_mask == NUWA_SNS_NON_WAKE_MASK);
    assert(act.disable_mask == 0u);
    assert(act.delivery[NUWA_SNS_ACCEL] == NUWA_SNS_DELIVERY_NO_WAKEUP);
    assert(act.delivery[NUWA_SNS_GYRO] == NUWA_SNS_DELIVERY_NO_WAKEUP);
    assert(act.delivery[NUWA_SNS_ALS] == NUWA_SNS_DELIVERY_NO_WAKEUP);
    assert(act.delivery[NUWA_SNS_PROX] == NUWA_SNS_DELIVERY_WAKEUP);

    /* Mark non-wakeup channels active and turn screen off: all 3 must disable. */
    st.active_mask = act.enable_mask;
    st.display_on = 0;
    assert(nuwa_sns_sleep_is_busy(&st) == 1);

    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.desired_mask == 0u);
    assert(act.enable_mask == 0u);
    assert(act.disable_mask == NUWA_SNS_NON_WAKE_MASK);

    st.active_mask &= ~act.disable_mask;
    assert(st.active_mask == 0u);
    assert(nuwa_sns_sleep_is_busy(&st) == 0);

    /* Turn screen on: idempotent re-enable of non-wakeup channels only. */
    st.display_on = 1;
    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.enable_mask == NUWA_SNS_NON_WAKE_MASK);
    assert(act.disable_mask == 0u);
    st.active_mask |= act.enable_mask;
    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.enable_mask == 0u);
    assert(act.disable_mask == 0u);
}

static void test_sleep_policy_call_prox_and_q190_reset(void) {
    NuwaSensorSleepState st;
    NuwaSensorSleepActions act;

    nuwa_sns_sleep_init(&st, 1);
    st.q190_up = 1;
    st.found_mask = NUWA_SNS_ALL_MASK;
    st.active_mask = NUWA_SNS_ALL_MASK;
    st.prox_wanted = 1;
    st.display_on = 0;

    /* During a call with screen off, keep proximity awake and disable the rest. */
    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.desired_mask == NUWA_SNS_BIT(NUWA_SNS_PROX));
    assert(act.disable_mask == NUWA_SNS_NON_WAKE_MASK);
    assert(act.enable_mask == 0u);
    assert(act.delivery[NUWA_SNS_PROX] == NUWA_SNS_DELIVERY_WAKEUP);

    /* q190 reset wipes found/active/up, and screen-off recovery must not re-enable non-wakeup. */
    nuwa_sns_sleep_on_q190_reset(&st);
    assert(st.q190_up == 0);
    assert(st.found_mask == 0u);
    assert(st.active_mask == 0u);
    st.q190_up = 1;
    st.found_mask = NUWA_SNS_ALL_MASK;
    nuwa_sns_sleep_recompute(&st, &act);
    assert(act.desired_mask == NUWA_SNS_BIT(NUWA_SNS_PROX));
    assert(act.enable_mask == NUWA_SNS_BIT(NUWA_SNS_PROX));
    assert(act.disable_mask == 0u);
}

static void test_rest_policy_sensors_bit(void) {
    struct nuwa_rest_state rest;
    memset(&rest, 0, sizeof(rest));
    assert(NUWA_BUSY_SENSORS == 9);
    assert(NUWA_BUSY_COUNT == 10);
    nuwa_rest_set_busy(&rest, NUWA_BUSY_SENSORS, 1);
    assert(nuwa_rest_sample_busy(&rest) == (1u << NUWA_BUSY_SENSORS));
    uint32_t cnt = 0u;
    assert(nuwa_rest_top_keeper(&rest, &cnt) == NUWA_BUSY_SENSORS);
    assert(cnt == 1u);
    nuwa_rest_set_busy(&rest, NUWA_BUSY_SENSORS, 0);
    assert(nuwa_rest_sample_busy(&rest) == 0u);
}

static void test_prox_hid_policy(void) {
    NuwaProxState ps;
    NuwaProxAction act;
    uint16_t mask = 0x1234u;
    uint32_t level = 999u;

    assert(NUWA_PROX_USAGE_PAGE == 0xFF00u);
    assert(NUWA_PROX_USAGE == 0x0008u);
    assert(NUWA_PROX_MASK_NEAR == 0x0440u);
    assert(NUWA_PROX_MASK_FAR == 0x0000u);

    nuwa_prox_init(&ps, 0);
    assert(ps.mode == NUWA_PROX_MODE_UNKNOWN);
    assert(nuwa_prox_copy_event(&ps, NUWA_PROX_EVENT_TYPE, &mask, &level) == 0);

    /* Sample arriving while UNKNOWN caches value without dispatching. */
    nuwa_prox_on_ssc_sample(&ps, NUWA_PROX_SSC_NEAR, 0x100000005ULL, &act);
    assert(act.dispatch_now == 0);
    assert(ps.has_sample == 1);
    assert(ps.last_near == 1);
    assert(ps.last_raw_adc == UINT32_MAX);
    assert(nuwa_prox_copy_event(&ps, NUWA_PROX_EVENT_TYPE, &mask, &level) == 0);

    /* Enable passive mode (1): must send enable and replay cached NEAR=0x0440. */
    nuwa_prox_set_detection_mode(&ps, 1u, &act);
    assert(ps.mode == NUWA_PROX_MODE_ACTIVE);
    assert(ps.mode_seq == 1u);
    assert(act.send_enable == 1);
    assert(act.send_disable == 0);
    assert(act.dispatch_now == 1);
    assert(act.mask == 0x0440u);
    assert(act.level == UINT32_MAX);
    ps.ssc_active = 1;

    /* copyEvent(14) returns snapshot; copyEvent(12) returns 0. */
    assert(nuwa_prox_copy_event(&ps, 14u, &mask, &level) == 1);
    assert(mask == 0x0440u && level == UINT32_MAX);
    assert(nuwa_prox_copy_event(&ps, 12u, &mask, &level) == 0);

    /* New FAR sample dispatches 0x0000 immediately. */
    nuwa_prox_on_ssc_sample(&ps, NUWA_PROX_SSC_FAR, 12u, &act);
    assert(act.dispatch_now == 1);
    assert(act.mask == 0x0000u);
    assert(act.level == 12u);

    /* Mode change 1 -> 3 replays latest FAR without toggling SSC off/on. */
    nuwa_prox_set_detection_mode(&ps, 3u, &act);
    assert(ps.mode_seq == 2u);
    assert(act.send_enable == 0);
    assert(act.send_disable == 0);
    assert(act.dispatch_now == 1);
    assert(act.mask == 0x0000u && act.level == 12u);

    /* Display off while active keeps proximity enabled. */
    nuwa_prox_on_display_power(&ps, 0, &act);
    assert(act.send_disable == 0);
    assert(act.send_enable == 0);

    /* Disable (0): sends disable and hides copyEvent(14). */
    nuwa_prox_set_detection_mode(&ps, 0u, &act);
    assert(ps.mode == NUWA_PROX_MODE_OFF);
    assert(act.send_disable == 1);
    ps.ssc_active = 0;
    assert(nuwa_prox_copy_event(&ps, 14u, &mask, &level) == 0);

    /* Stale sample in OFF caches silently. */
    nuwa_prox_on_ssc_sample(&ps, NUWA_PROX_SSC_NEAR, 777u, &act);
    assert(act.dispatch_now == 0);
    assert(nuwa_prox_copy_event(&ps, 14u, &mask, &level) == 0);

    /* Re-enable (1): sends enable and replays latest NEAR (777). */
    nuwa_prox_set_detection_mode(&ps, 1u, &act);
    assert(act.send_enable == 1);
    assert(act.dispatch_now == 1);
    assert(act.mask == 0x0440u && act.level == 777u);
}

static void test_prox_769_routing_and_ssc_parse(void) {
    assert(nuwa_prox_should_route_769(0, 1u, 2u, 1u, 2u) == 0);
    assert(nuwa_prox_should_route_769(1, 0xababULL, 0xababULL, 1u, 2u) == 0);
    assert(nuwa_prox_should_route_769(1, 1u, 2u, 0u, 0u) == 0);
    assert(nuwa_prox_should_route_769(1, 1u, 2u, 1u, 2u) == 1);

    /* Protobuf payload: field 1 (varint)=1 (NEAR), field 2 (varint)=420 (raw_adc), field 3 (varint)=3 (status) */
    const uint8_t pb[] = { 0x08, 0x01, 0x10, 0xA4, 0x03, 0x18, 0x03 };
    SscProximityEvent ev;
    assert(ssc_parse_proximity_event(pb, (uint32_t)sizeof(pb), &ev) == 0);
    assert(ev.type == 1);
    assert(ev.raw_adc == 420u);
    assert(ev.status == 3);
}

static void test_sensors_hid_descriptors_and_reports(void) {
    const NuwaHidKind *pk = nsh_kind(NSH_KIND_PROX);
    assert(pk != NULL);
    assert(pk->page == 0xFF00u && pk->usage == 0x0008u && pk->placement == 1u);
    assert(strcmp(pk->transport, "ADSP") == 0);
    assert(nsh_prox_mask(1) == 0x0440u);
    assert(nsh_prox_mask(0) == 0x0000u);
    assert(nsh_prox_level(-5) == 0u && nsh_prox_level(512) == 512u);
    assert(nsh_light_lux(-1) == 0u && nsh_light_lux(250000) == 100000u);

    uint8_t desc[128];
    uint32_t dlen = 0u;
    assert(nsh_combined_descriptor(NSH_KIND_PROX, 0, desc, (uint32_t)sizeof(desc), &dlen) == 0);
    assert(dlen > 30u);
    assert(nsh_combined_descriptor(NSH_KIND_PROX, 1, desc, 4u, &dlen) == -1);

    uint8_t m[7] = {0};
    assert(nsh_pack_motion_report(NSH_KIND_ACCEL, 65536, -65536, 0, m) == 7);
    assert(m[0] == NSH_ACCEL_REPORT);
    assert((int16_t)(m[1] | (m[2] << 8)) == 1000);
    assert((int16_t)(m[3] | (m[4] << 8)) == -1000);

    uint8_t o[10] = {0};
    assert(nsh_orient_report(3, 0x1122334455667788ULL, o) == 10);
    assert(o[0] == NSH_ORIENT_REPORT && o[1] == (1u << 3));
    assert(o[2] == 0x88u && o[9] == 0x11u);
}

int main(void) {
    test_sleep_policy_screen_cycle();
    test_sleep_policy_call_prox_and_q190_reset();
    test_rest_policy_sensors_bit();
    test_prox_hid_policy();
    test_prox_769_routing_and_ssc_parse();
    test_sensors_hid_descriptors_and_reports();
    printf("test_nuwa_sensors_wave1_host: PASS\n");
    return 0;
}

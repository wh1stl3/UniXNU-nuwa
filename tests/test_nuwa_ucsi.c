/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host unit tests for NuwaUcsiCore.h + NuwaUcsi.c (UCSI 1.2/2.0 over PMIC GLINK). */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "NuwaUcsi.c"

static uint64_t get_write_control(const uint8_t *msg, uint32_t len) {
    assert(len >= 12u + 48u + 4u);
    assert(ucsi_get32(msg) == QCOM_UCSI_OWNER);
    assert(ucsi_get32(msg + 4) == 1u);
    assert(ucsi_get32(msg + 8) == kUcsiOpWrite);
    uint64_t lo = ucsi_get32(msg + 12u + kUcsiOffControl);
    uint64_t hi = ucsi_get32(msg + 12u + kUcsiOffControl + 4u);
    return lo | (hi << 32);
}

static void assert_read_req(const uint8_t *msg, uint32_t len) {
    assert(len == 12u);
    assert(ucsi_get32(msg) == QCOM_UCSI_OWNER);
    assert(ucsi_get32(msg + 4) == 1u);
    assert(ucsi_get32(msg + 8) == kUcsiOpRead);
}

static uint32_t make_write_ack(uint8_t *buf) {
    memset(buf, 0, 16u);
    ucsi_put32(buf, QCOM_UCSI_OWNER);
    ucsi_put32(buf + 4, 1u);
    ucsi_put32(buf + 8, kUcsiOpWrite);
    ucsi_put32(buf + 12, 0u);
    return 16u;
}

static uint32_t make_notify(uint8_t *buf) {
    memset(buf, 0, 16u);
    ucsi_put32(buf, QCOM_UCSI_OWNER);
    ucsi_put32(buf + 4, 2u);
    ucsi_put32(buf + 8, kUcsiOpNotify);
    ucsi_put32(buf + 12, 0u);
    return 16u;
}

static uint32_t make_read_rsp(uint8_t *buf, uint16_t version, uint32_t cci, const uint8_t *mi, uint32_t mi_len) {
    const uint32_t total = 16u + 48u;
    memset(buf, 0, total);
    ucsi_put32(buf, QCOM_UCSI_OWNER);
    ucsi_put32(buf + 4, 1u);
    ucsi_put32(buf + 8, kUcsiOpRead);
    buf[12u + kUcsiOffVersion] = (uint8_t)(version & 0xffu);
    buf[12u + kUcsiOffVersion + 1u] = (uint8_t)(version >> 8);
    ucsi_put32(buf + 12u + kUcsiOffCci, cci);
    if (mi && mi_len > 0u) {
        assert(mi_len <= 16u);
        memcpy(buf + 12u + kUcsiOffMessageIn, mi, mi_len);
    }
    return total;
}

static uint32_t make_conn_status(int connect_change, uint32_t power_op_mode, int connected,
                                 int power_dir, int usb, uint32_t partner) {
    return ((uint32_t)(connect_change ? 1u : 0u) << 14) |
           ((power_op_mode & 7u) << 16) |
           ((uint32_t)(connected ? 1u : 0u) << 19) |
           ((uint32_t)(power_dir ? 1u : 0u) << 20) |
           ((uint32_t)(usb ? 1u : 0u) << 21) |
           ((partner & 7u) << 29);
}

static void step_write_then_read(uint16_t ver, uint32_t cci, const uint8_t *mi, uint32_t mi_len,
                                 uint8_t *out, uint32_t *out_len) {
    uint8_t rx[QCOM_UCSI_MAX_MESSAGE];
    uint32_t rx_len = make_write_ack(rx);
    uint32_t n = qcom_ucsi_receive(rx, rx_len, out);
    assert_read_req(out, n);

    rx_len = make_read_rsp(rx, ver, cci, mi, mi_len);
    *out_len = qcom_ucsi_receive(rx, rx_len, out);
}

static void test_full_init_and_flows(void) {
    uint8_t out[QCOM_UCSI_MAX_MESSAGE];
    uint8_t rx[QCOM_UCSI_MAX_MESSAGE];
    uint32_t n = 0u, rx_len = 0u;
    const uint16_t ver = 0x0120u;

    /* 1. Start -> FirstRead */
    n = qcom_ucsi_start(out);
    assert_read_req(out, n);
    assert(gUcsi.state == kUcsiFirstRead);
    assert(!qcom_ucsi_connection(NULL, NULL));

    /* FirstRead sees latched RESET_COMPLETE -> ClearReset (SET_NTFY_ENABLE(0)) */
    rx_len = make_read_rsp(rx, ver, kUcsiCciResetComplete, NULL, 0u);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert(gUcsi.state == kUcsiClearing);
    assert(get_write_control(out, n) == kUcsiClearReset);

    /* Clearing -> PPM_RESET */
    step_write_then_read(ver, kUcsiCciCommandComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiResetting);
    assert(get_write_control(out, n) == kUcsiReset);

    /* PPM_RESET -> SET_NTFY_ENABLE(MIN) */
    step_write_then_read(ver, kUcsiCciResetComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiEnableMin);
    assert(get_write_control(out, n) == kUcsiCmdEnableMin);

    /* EnableMin -> ACK_CC */
    step_write_then_read(ver, kUcsiCciCommandComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiAckEnableMin);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    /* AckEnableMin -> GET_CAPABILITY */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiGetCap);
    assert(get_write_control(out, n) == kUcsiGetCapability);

    /* GetCap -> 1 connector, features = 0x0000 -> ACK_CC */
    uint8_t cap_mi[16];
    memset(cap_mi, 0, sizeof cap_mi);
    cap_mi[4] = 1u; /* num_connectors = 1 */
    step_write_then_read(ver, kUcsiCciCommandComplete, cap_mi, sizeof cap_mi, out, &n);
    assert(gUcsi.state == kUcsiAckGetCap);
    assert(gUcsi.num_connectors == 1u);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    /* AckGetCap -> GET_CONNECTOR_CAP(1) */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiGetConnCap);
    assert(get_write_control(out, n) == (kUcsiCmdGetConnCap | (1ull << 16)));

    /* GetConnCap -> ACK_CC */
    uint8_t ccap_mi[4];
    ucsi_put32(ccap_mi, 0x000000ffu);
    step_write_then_read(ver, kUcsiCciCommandComplete, ccap_mi, sizeof ccap_mi, out, &n);
    assert(gUcsi.state == kUcsiAckGetConnCap);
    assert(gUcsi.last_conn_cap == 0x000000ffu);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    /* AckGetConnCap -> GET_CONNECTOR_STATUS(1) */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiGetInitStatus);
    assert(get_write_control(out, n) == kUcsiStatus);

    /* GetInitStatus: PD sink connected (power_op_mode=3, power_dir=0, usb=1, partner=DFP) */
    const uint32_t pd_sink_dfp = make_conn_status(0, kUcsiPwrOpModePd, 1, 0, 1, kUcsiPartnerDfp);
    uint8_t sts_mi[4];
    ucsi_put32(sts_mi, pd_sink_dfp);
    step_write_then_read(ver, kUcsiCciCommandComplete, sts_mi, sizeof sts_mi, out, &n);
    assert(gUcsi.state == kUcsiAckInitStatus);
    assert(get_write_control(out, n) == kUcsiAckCommand);
    /* Not ready yet -> qcom_ucsi_connection must still return false */
    assert(!qcom_ucsi_connection(NULL, NULL));

    /* AckInitStatus -> SET_NTFY_ENABLE(supported) */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiEnabling);
    assert(get_write_control(out, n) == (0x05ull | ucsi_supported_ntfy(ver, 0u)));

    /* Enabling -> ACK_CC */
    step_write_then_read(ver, kUcsiCciCommandComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiAckEnable);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    /* AckEnable -> PostEnableRead */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiPostEnableRead);
    assert(gUcsi.ready == 1);
    assert_read_req(out, n);

    /* PostEnableRead (no pending change) -> Ready */
    rx_len = make_read_rsp(rx, ver, 0u, NULL, 0u);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert(n == 0u);
    assert(gUcsi.state == kUcsiReady);
    assert(!qcom_ucsi_polling());

    /* 2. qcom_ucsi_connection returns PD sink (power_op_mode == 3 && power_dir == 0) */
    uint32_t gen = 0u, status = 0u;
    assert(qcom_ucsi_connection(&gen, &status));
    assert(gen == 1u);
    assert(status == pd_sink_dfp);
    assert(((status >> 16) & 7u) == kUcsiPwrOpModePd);
    assert(((status >> 20) & 1u) == 0u);

    /* Check telemetry row & vbus recording */
    qcom_dwc3_vbus(1);
    char row[256];
    nuwa_ucsi_status_row(row, sizeof row);
    assert(strstr(row, "UCSI st=9 ver=0x0120 ready=1 conn=1 pd=3 pdir=0 usb=1 part=1") != NULL);
    assert(strstr(row, "vbus=1") != NULL);

    /* 3. Connector change notification -> IndRead -> AskStatus -> AckStatus(ACK_CC) -> AckChangeSent(ACK_CI) -> Ready */
    rx_len = make_notify(rx);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert(gUcsi.state == kUcsiIndRead);
    assert_read_req(out, n);

    /* IndRead sees connector 1 change in CCI bits 7:1 */
    rx_len = make_read_rsp(rx, ver, (1u << 1), NULL, 0u);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert(gUcsi.state == kUcsiAskStatus);
    assert(get_write_control(out, n) == kUcsiStatus);

    /* AskStatus returns updated status (connect_change=1, still PD sink + DFP) -> ACK_CC (bit 17 ONLY) */
    const uint32_t pd_sink_chg = make_conn_status(1, kUcsiPwrOpModePd, 1, 0, 1, kUcsiPartnerDfp);
    ucsi_put32(sts_mi, pd_sink_chg);
    step_write_then_read(ver, kUcsiCciCommandComplete, sts_mi, sizeof sts_mi, out, &n);
    assert(gUcsi.state == kUcsiAckStatus);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    /* AckStatus -> ACK_CI (bit 16 ONLY, strict separate UCSI 6.5.4) */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiAckChangeSent);
    assert(get_write_control(out, n) == kUcsiAckChange);
    assert(gUcsi.changes == 1u);

    /* AckChangeSent -> Ready */
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(n == 0u);
    assert(gUcsi.state == kUcsiReady);
    assert(qcom_ucsi_connection(&gen, &status));
    assert(gen == 2u);

    /* 4. qcom_ucsi_request_data_host sends SET_UOR(DFP) only when PD sink + DFP partner */
    assert(qcom_ucsi_data_host() == 0);
    n = qcom_ucsi_request_data_host(out);
    assert(gUcsi.state == kUcsiSetDataHost);
    assert(get_write_control(out, n) == kUcsiDataHost);

    /* 5. Unexpected CCI_BUSY during SET_UOR triggers CANCEL -> ACK_CC -> clean recovery to Ready */
    const uint32_t errs_before = gUcsi.errors;
    step_write_then_read(ver, kUcsiCciBusy, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiCancelling);
    assert(gUcsi.errors == errs_before + 1u);
    assert(get_write_control(out, n) == kUcsiCancel);

    step_write_then_read(ver, kUcsiCciCancelComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiAckCancel);
    assert(get_write_control(out, n) == kUcsiAckCommand);

    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(n == 0u);
    assert(gUcsi.state == kUcsiReady);
    assert(gUcsi.data_host_error == 1);
    assert(qcom_ucsi_data_host() == -95);
    /* Must NOT resend SET_UOR after error until reconnect */
    assert(qcom_ucsi_request_data_host(out) == 0u);

    /* Reconnect with non-PD (Type-C 1.5A, power_op_mode=4) -> SET_UOR must NOT be sent */
    rx_len = make_notify(rx);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert_read_req(out, n);
    rx_len = make_read_rsp(rx, ver, (1u << 1), NULL, 0u);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert(gUcsi.state == kUcsiAskStatus);

    const uint32_t non_pd_status = make_conn_status(1, 4u, 1, 0, 1, kUcsiPartnerDfp);
    ucsi_put32(sts_mi, non_pd_status);
    step_write_then_read(ver, kUcsiCciCommandComplete, sts_mi, sizeof sts_mi, out, &n);
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiReady);
    assert(qcom_ucsi_request_data_host(out) == 0u);

    /* Reconnect with PD sink + UFP partner -> SET_UOR must NOT be sent, data_host == 1 */
    rx_len = make_notify(rx);
    n = qcom_ucsi_receive(rx, rx_len, out);
    assert_read_req(out, n);
    rx_len = make_read_rsp(rx, ver, (1u << 1), NULL, 0u);
    n = qcom_ucsi_receive(rx, rx_len, out);
    const uint32_t pd_sink_ufp = make_conn_status(1, kUcsiPwrOpModePd, 1, 0, 1, kUcsiPartnerUfp);
    ucsi_put32(sts_mi, pd_sink_ufp);
    step_write_then_read(ver, kUcsiCciCommandComplete, sts_mi, sizeof sts_mi, out, &n);
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    step_write_then_read(ver, kUcsiCciAckComplete, NULL, 0u, out, &n);
    assert(gUcsi.state == kUcsiReady);
    assert(qcom_ucsi_request_data_host(out) == 0u);
    assert(qcom_ucsi_data_host() == 1);
}

int main(void) {
    test_full_init_and_flows();
    printf("TEST_NUWA_UCSI PASS\n");
    return 0;
}

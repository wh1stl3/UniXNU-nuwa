/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "NuwaBasebandLoc.h"
#include "NuwaBasebandQmi.h"

static void test_mp_assign_validator(void) {
    const uint64_t base = 0x81480000ull;
    const uint64_t block_bytes = 192ull;
    assert(nuwa_bb_validate_mp_assign_args(
        NUWA_SMC_MP_ASSIGN_CMD, NUWA_SMC_MP_ASSIGN_ARGINFO,
        base + 64ull, 16ull, base, base + block_bytes, base, block_bytes) == 0);

    /* Reject the old Wave 2/3 x5=0 TZ reset bug. */
    assert(nuwa_bb_validate_mp_assign_args(
        NUWA_SMC_MP_ASSIGN_CMD, NUWA_SMC_MP_ASSIGN_ARGINFO,
        base, 64ull, base + 128ull, 0ull, base, block_bytes) != 0);

    /* Reject unaligned base or wrong cmd/arginfo. */
    assert(nuwa_bb_validate_mp_assign_args(
        NUWA_SMC_MP_ASSIGN_CMD, NUWA_SMC_MP_ASSIGN_ARGINFO,
        base + 65ull, 16ull, base + 1ull, base + 1ull + block_bytes, base + 1ull, block_bytes) != 0);
    assert(nuwa_bb_validate_mp_assign_args(
        0x01ull, NUWA_SMC_MP_ASSIGN_ARGINFO,
        base + 64ull, 16ull, base, base + block_bytes, base, block_bytes) != 0);
}

static void test_loc_builders_and_parser(void) {
    uint8_t buf[128];
    assert(nuwa_loc_build_reg_events(buf, sizeof(buf), 1u, NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT) == 18u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_REG_EVENTS_REQ);
    assert(nuwa_loc_rd64(buf + 10u) == 3ull);

    assert(nuwa_loc_build_set_op_mode(buf, sizeof(buf), 2u, NUWA_QMI_LOC_OP_STANDALONE) == 14u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_SET_OP_MODE_REQ);
    assert(nuwa_loc_rd32(buf + 10u) == NUWA_QMI_LOC_OP_STANDALONE);

    assert(nuwa_loc_build_start(buf, sizeof(buf), 3u, 1u, 1000u) == 25u);
    assert(nuwa_loc_build_stop(buf, sizeof(buf), 4u, 1u) == 11u);

    /* Construct a synthetic POSITION_REPORT_IND (0x0024). */
    uint8_t ind[64];
    memset(ind, 0, sizeof(ind));
    ind[0] = 0x04u; /* indication */
    nuwa_loc_wr16(ind + 1u, 5u);
    nuwa_loc_wr16(ind + 3u, NUWA_QMI_LOC_POSITION_IND);
    size_t off = 7u;
    ind[off++] = 0x01u; nuwa_loc_wr16(ind + off, 4u); off += 2u; nuwa_loc_wr32(ind + off, 0u); off += 4u;
    double lat = 31.2304, lon = 121.4737;
    uint64_t lraw = 0, nraw = 0;
    memcpy(&lraw, &lat, 8u);
    memcpy(&nraw, &lon, 8u);
    ind[off++] = 0x10u; nuwa_loc_wr16(ind + off, 8u); off += 2u; nuwa_loc_wr64(ind + off, lraw); off += 8u;
    ind[off++] = 0x11u; nuwa_loc_wr16(ind + off, 8u); off += 2u; nuwa_loc_wr64(ind + off, nraw); off += 8u;
    float hacc = 4.5f;
    uint32_t hraw = 0;
    memcpy(&hraw, &hacc, 4u);
    ind[off++] = 0x12u; nuwa_loc_wr16(ind + off, 4u); off += 2u; nuwa_loc_wr32(ind + off, hraw); off += 4u;
    ind[off++] = 0x2cu; nuwa_loc_wr16(ind + off, 1u); off += 2u; ind[off++] = 12u;
    nuwa_loc_wr16(ind + 5u, (uint16_t)(off - 7u));

    NuwaGnssFix fix;
    assert(nuwa_loc_parse_pos_ind(ind, off, &fix) == 0);
    assert(fix.valid == 1u && fix.sv_used == 12u && fix.hacc_mm == 4500u);
    assert(fix.lat_e7 > 310000000 && fix.lon_e7 > 1210000000);
    assert(nuwa_loc_parse_pos_ind(ind, 10u, &fix) != 0); /* truncated */
}

static void test_gnss_sleep_gate(void) {
    NuwaGnssGate g = { 0u, 0u, 0u, 0u };
    assert(nuwa_gnss_gate_step(&g) == 0);
    g.loc_ready = 1u;
    g.client_active = 1u;
    assert(nuwa_gnss_gate_step(&g) == 0); /* screen off: must NOT start */
    g.screen_on = 1u;
    assert(nuwa_gnss_gate_step(&g) == 1); /* start */
    assert(nuwa_gnss_gate_step(&g) == 0);
    g.screen_on = 0u;
    assert(nuwa_gnss_gate_step(&g) == -1); /* immediate stop on screen-off */
    assert(g.streaming == 0u);
}

static void test_qmi_resp_ok_and_backoff(void) {
    /* Valid QMI response with result == 0 */
    uint8_t ok[14] = { 0x02u, 1u, 0u, 0x21u, 0u, 7u, 0u, 0x02u, 4u, 0u, 0u, 0u, 0u, 0u };
    assert(nuwa_qmi_resp_ok(ok, sizeof(ok)) == 1);

    /* QMI error result == 1 */
    uint8_t err[14] = { 0x02u, 1u, 0u, 0x21u, 0u, 7u, 0u, 0x02u, 4u, 0u, 1u, 0u, 57u, 0u };
    assert(nuwa_qmi_resp_ok(err, sizeof(err)) == 0);

    /* Request / truncated */
    uint8_t req[14] = { 0x00u, 1u, 0u, 0x21u, 0u, 7u, 0u, 0x02u, 4u, 0u, 0u, 0u, 0u, 0u };
    assert(nuwa_qmi_resp_ok(req, sizeof(req)) == 0);
    assert(nuwa_qmi_resp_ok(ok, 10u) == 0);

    /* Exponential backoff: screen-off is always 60 s; screen-on steps 50 -> 250 -> 1000 -> 5000 ms */
    assert(nuwa_bb_handshake_backoff_ms(0u, 0u) == 60000u);
    assert(nuwa_bb_handshake_backoff_ms(2u, 0u) == 60000u);
    assert(nuwa_bb_handshake_backoff_ms(0u, 1u) == 50u);
    assert(nuwa_bb_handshake_backoff_ms(1u, 1u) == 250u);
    assert(nuwa_bb_handshake_backoff_ms(2u, 1u) == 1000u);
    assert(nuwa_bb_handshake_backoff_ms(3u, 1u) == 5000u);
    assert(nuwa_bb_handshake_backoff_ms(99u, 1u) == 5000u);
}

static void test_rmtfs_path_mapping(void) {
    assert(nuwa_rmtfs_path_to_idx("/boot/modem_fs1") == 0);
    assert(nuwa_rmtfs_path_to_idx("/boot/modem_fs2") == 1);
    assert(nuwa_rmtfs_path_to_idx("/boot/modem_fsc") == 2);
    assert(nuwa_rmtfs_path_to_idx("/boot/modem_fsg") == 3);
    assert(nuwa_rmtfs_path_to_idx("modemst1") == 0);
    assert(nuwa_rmtfs_path_to_idx("modemst2") == 1);
    assert(nuwa_rmtfs_path_to_idx("fsc") == 2);
    assert(nuwa_rmtfs_path_to_idx("fsg") == 3);
    assert(nuwa_rmtfs_path_to_idx("/boot/unknown") == -1);
    assert(nuwa_rmtfs_path_to_idx("") == -1);
    assert(nuwa_rmtfs_path_to_idx(NULL) == -1);
}

static void test_dms_set_op_mode_builder(void) {
    uint8_t buf[16];
    assert(nuwa_qmi_build_dms_set_op_mode(buf, 10u, 1u, 0x00u) == 0u);
    size_t n = nuwa_qmi_build_dms_set_op_mode(buf, sizeof(buf), 0x1234u, 0x00u);
    assert(n == 11u);
    assert(buf[0] == 0x00u);
    assert(nuwa_qmi_rd16(buf + 1u) == 0x1234u);
    assert(nuwa_qmi_rd16(buf + 3u) == NUWA_QMI_DMS_SET_OPERATING_MODE);
    assert(nuwa_qmi_rd16(buf + 5u) == 4u);
    assert(buf[7] == 0x01u && nuwa_qmi_rd16(buf + 8u) == 1u && buf[10] == 0x00u);
}

static void test_tftp_rel_mapping(void) {
    char out[128];
    assert(nuwa_tftp_rel_to_modem_path("firmware/image/mcfg_sw.mbn", out, sizeof(out)) == 1);
    assert(strcmp(out, "image/mcfg_sw.mbn") == 0);
    assert(nuwa_tftp_rel_to_modem_path("vendor/firmware_mnt/image/modemr.jsn", out, sizeof(out)) == 1);
    assert(strcmp(out, "image/modemr.jsn") == 0);
    assert(nuwa_tftp_rel_to_modem_path("vendor/firmware/foo.bin", out, sizeof(out)) == 1);
    assert(strcmp(out, "image/foo.bin") == 0);
    assert(nuwa_tftp_rel_to_modem_path("firmware/bar.bin", out, sizeof(out)) == 1);
    assert(strcmp(out, "image/bar.bin") == 0);
    assert(nuwa_tftp_rel_to_modem_path("image/already.mbn", out, sizeof(out)) == 1);
    assert(strcmp(out, "image/already.mbn") == 0);
    assert(nuwa_tftp_rel_to_modem_path("other/file.bin", out, sizeof(out)) == 1);
    assert(strcmp(out, "other/file.bin") == 0);
    assert(nuwa_tftp_rel_to_modem_path("", out, sizeof(out)) == 0);
    assert(nuwa_tftp_rel_to_modem_path(NULL, out, sizeof(out)) == 0);
}

int main(void) {
    test_mp_assign_validator();
    test_loc_builders_and_parser();
    test_gnss_sleep_gate();
    test_qmi_resp_ok_and_backoff();
    test_rmtfs_path_mapping();
    test_dms_set_op_mode_builder();
    test_tftp_rel_mapping();
    printf("test_nuwa_baseband_phase2_host: PASS\n");
    return 0;
}

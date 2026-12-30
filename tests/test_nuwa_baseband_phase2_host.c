/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NuwaBasebandLoc.h"
#include "NuwaBasebandQmi.h"
#include "NuwaModemTftp.h"
#include "NuwaModemTftpRam.h"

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
    assert(nuwa_loc_build_reg_events(buf, sizeof(buf), 1u, NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT) == 31u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_REG_EVENTS_REQ);
    assert(nuwa_loc_rd64(buf + 10u) == 3ull);
    assert(buf[18] == 0x10u && memcmp(buf + 21u, "AFW", 3u) == 0);
    assert(buf[24] == 0x11u && nuwa_loc_rd32(buf + 27u) == 1u);

    assert(nuwa_loc_build_set_op_mode(buf, sizeof(buf), 2u, NUWA_QMI_LOC_OP_STANDALONE) == 14u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_SET_OP_MODE_REQ);
    assert(nuwa_loc_rd32(buf + 10u) == NUWA_QMI_LOC_OP_STANDALONE);

    assert(nuwa_loc_build_inject_utc(buf, sizeof(buf), 3u, 1700000000000ull) == 32u);
    assert(nuwa_loc_rd16(buf + 3u) == NUWA_QMI_LOC_INJECT_UTC_REQ);

    assert(nuwa_loc_build_start(buf, sizeof(buf), 4u, 1u, 1000u) == 32u);
    assert(buf[11] == 0x10u && nuwa_loc_rd32(buf + 14u) == 1u);
    assert(buf[18] == 0x12u && nuwa_loc_rd32(buf + 21u) == 1u);
    assert(buf[25] == 0x13u && nuwa_loc_rd32(buf + 28u) == 1000u);
    assert(nuwa_loc_build_stop(buf, sizeof(buf), 5u, 1u) == 11u);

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

static void *host_alloc(size_t bytes) { return calloc(1u, bytes); }
static void host_free(void *ptr, size_t bytes) { (void)bytes; free(ptr); }

struct tftp_test_ctx {
    struct nuwa_tftp_ram_overlay ov;
    int force_write_fail;
    uint32_t last_local_port;
    uint16_t last_op;
    uint16_t last_err;
    uint16_t last_blk;
    uint32_t last_len;
    uint32_t sent_count;
    uint8_t last_pkt[520];
};

static int tftp_test_stat(void *c, const char *p, uint32_t *sz) {
    struct tftp_test_ctx *t = (struct tftp_test_ctx *)c;
    return nuwa_tftp_ram_stat(&t->ov, p, sz);
}

static int tftp_test_read(void *c, const char *p, uint32_t off, void *dst, uint32_t len, uint32_t *got) {
    struct tftp_test_ctx *t = (struct tftp_test_ctx *)c;
    return nuwa_tftp_ram_read(&t->ov, p, off, dst, len, got);
}

static int tftp_test_write(void *c, const char *p, uint32_t off, const void *src, uint32_t len) {
    struct tftp_test_ctx *t = (struct tftp_test_ctx *)c;
    if (t->force_write_fail && len > 0u) return -28;
    return nuwa_tftp_ram_write(&t->ov, p, off, src, len);
}

static int tftp_test_send(void *c, uint32_t local_port, uint32_t dst_node, uint32_t dst_port,
                          const uint8_t *data, uint32_t len) {
    (void)dst_node; (void)dst_port;
    struct tftp_test_ctx *t = (struct tftp_test_ctx *)c;
    t->sent_count++;
    t->last_local_port = local_port;
    t->last_len = len;
    if (len >= 2u) t->last_op = (uint16_t)(((uint32_t)data[0] << 8) | data[1]);
    if (len >= 4u) {
        uint16_t v = (uint16_t)(((uint32_t)data[2] << 8) | data[3]);
        if (t->last_op == QCOM_TFTP_ERROR) t->last_err = v;
        else t->last_blk = v;
    }
    if (len <= sizeof(t->last_pkt)) memcpy(t->last_pkt, data, len);
    return 0;
}

static void test_tftp_ram_overlay_and_candidates(void) {
    struct nuwa_tftp_ram_overlay ov;
    nuwa_tftp_ram_init(&ov, host_alloc, host_free);

    /* Create/truncate, write, stat, read, overwrite truncate */
    assert(nuwa_tftp_ram_write(&ov, "mcfg.tmp", 0u, NULL, 0u) == 0);
    assert(nuwa_tftp_ram_write(&ov, "mcfg.tmp", 0u, "hello world", 11u) == 0);
    uint32_t sz = 0u, got = 0u;
    assert(nuwa_tftp_ram_stat(&ov, "mcfg.tmp", &sz) == 0 && sz == 11u);
    char buf[32] = { 0 };
    assert(nuwa_tftp_ram_read(&ov, "mcfg.tmp", 6u, buf, 10u, &got) == 0 && got == 5u);
    assert(strcmp(buf, "world") == 0);

    assert(nuwa_tftp_ram_write(&ov, "mcfg.tmp", 0u, NULL, 0u) == 0);
    assert(nuwa_tftp_ram_stat(&ov, "mcfg.tmp", &sz) == 0 && sz == 0u);

    /* Reject traversal, backslash, and > 1 MiB */
    assert(nuwa_tftp_ram_write(&ov, "../escape", 0u, "x", 1u) < 0);
    assert(nuwa_tftp_ram_write(&ov, "a\\b", 0u, "x", 1u) < 0);
    assert(nuwa_tftp_ram_write(&ov, "big.bin", NUWA_TFTP_RAM_SLOT_MAX, "x", 1u) < 0);

    /* Fill remaining slots and reject 9th */
    for (unsigned i = 1u; i < NUWA_TFTP_RAM_SLOTS; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "slot_%u", i);
        assert(nuwa_tftp_ram_write(&ov, name, 0u, NULL, 0u) == 0);
    }
    assert(nuwa_tftp_ram_write(&ov, "overflow_slot", 0u, NULL, 0u) < 0);
    nuwa_tftp_ram_destroy(&ov);

    /* Candidate path builder */
    char cands[3][NUWA_TFTP_RAM_PATH_MAX];
    unsigned n = nuwa_tftp_fat_candidates("/firmware/image/modem_pr/mcfg/foo.mbn", cands);
    assert(n >= 1u && strcmp(cands[0], "image/modem_pr/mcfg/foo.mbn") == 0);

    n = nuwa_tftp_fat_candidates("modem_pr/mcfg/bar.mbn", cands);
    assert(n == 2u && strcmp(cands[0], "modem_pr/mcfg/bar.mbn") == 0);
    assert(strcmp(cands[1], "image/modem_pr/mcfg/bar.mbn") == 0);
    assert(nuwa_tftp_fat_candidates("../bad", cands) == 0u);

    /* Protocol-level WRQ /readonly/ denial, /readwrite/ roundtrip, write_file failure -> ERROR */
    struct tftp_test_ctx tc;
    memset(&tc, 0, sizeof(tc));
    nuwa_tftp_ram_init(&tc.ov, host_alloc, host_free);
    struct qcom_sdx70_tftp_ops ops = { &tc, tftp_test_stat, tftp_test_read, tftp_test_write };
    struct qcom_tftp_state st;
    qcom_tftp_init(&st, &ops, tftp_test_send, &tc);

    const uint8_t ro_wrq[] = {
        0, QCOM_TFTP_WRQ,
        '/', 'r', 'e', 'a', 'd', 'o', 'n', 'l', 'y', '/', 'a', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5000u, ro_wrq, (uint32_t)sizeof(ro_wrq));
    assert(tc.last_op == QCOM_TFTP_ERROR && tc.last_err == 2u);
    assert(st.slots[0].active == 0u);

    const uint8_t rw_wrq[] = {
        0, QCOM_TFTP_WRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'x', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0
    };
    tc.last_op = 0u;
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5001u, rw_wrq, (uint32_t)sizeof(rw_wrq));
    assert(tc.last_op == QCOM_TFTP_ACK && tc.last_blk == 0u);
    assert(st.slots[0].active == 1u && st.slots[0].is_rw_overlay == 1u);

    const uint8_t rw_data[] = { 0, QCOM_TFTP_DATA, 0, 1, 'O', 'K', '!' };
    qcom_tftp_receive(&st, st.slots[0].local_port, 2u, 0x5001u, rw_data, (uint32_t)sizeof(rw_data));
    assert(tc.last_op == QCOM_TFTP_ACK && tc.last_blk == 1u);
    assert(st.slots[0].active == 0u);

    /* RRQ reads back the exact RAM overlay bytes */
    const uint8_t rw_rrq[] = {
        0, QCOM_TFTP_RRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'x', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5002u, rw_rrq, (uint32_t)sizeof(rw_rrq));
    assert(tc.last_op == QCOM_TFTP_DATA && tc.last_len == 7u && memcmp(tc.last_pkt + 4u, "OK!", 3u) == 0);

    /* Forced write_file failure must send TFTP ERROR (no ACK) and deactivate slot */
    tc.force_write_fail = 1;
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5003u, rw_wrq, (uint32_t)sizeof(rw_wrq));
    assert(tc.last_op == QCOM_TFTP_ACK);
    uint32_t fail_port = tc.last_local_port;
    assert(fail_port >= QCOM_TFTP_TRANSFER_PORT_BASE);
    uint32_t fail_idx = fail_port - QCOM_TFTP_TRANSFER_PORT_BASE;
    assert(st.slots[fail_idx].active == 1u);
    qcom_tftp_receive(&st, fail_port, 2u, 0x5003u, rw_data, (uint32_t)sizeof(rw_data));
    assert(tc.last_op == QCOM_TFTP_ERROR && tc.last_err == 3u && st.slots[fail_idx].active == 0u);
    tc.force_write_fail = 0;

    /* ENOENT error MUST be sent from session local_port (>= 0x4010), NOT listen port 0x4003. */
    const uint8_t rw_miss_rrq[] = {
        0, QCOM_TFTP_RRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'm', 'c', 'f', 'g', '.', 't', 'm', 'p', 0,
        'o', 'c', 't', 'e', 't', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5010u, rw_miss_rrq, (uint32_t)sizeof(rw_miss_rrq));
    assert(tc.last_op == QCOM_TFTP_ERROR && tc.last_err == 1u);
    assert(tc.last_local_port >= QCOM_TFTP_TRANSFER_PORT_BASE && tc.last_local_port != 0x4003u);
    assert(st.rw_probe_miss_count == 1u && st.ro_miss_count == 0u);

    /* /readonly/ miss must increment ro_miss_count and populate the 3-entry ring. */
    const char *ro_misses[4] = {
        "/readonly/a.mbn", "/readonly/b.mbn", "/readonly/c.mbn", "/readonly/d.mbn"
    };
    for (unsigned i = 0u; i < 4u; ++i) {
        uint8_t pkt[64];
        size_t plen = strlen(ro_misses[i]);
        pkt[0] = 0; pkt[1] = QCOM_TFTP_RRQ;
        memcpy(pkt + 2, ro_misses[i], plen + 1u);
        memcpy(pkt + 3 + plen, "octet", 6u);
        qcom_tftp_receive(&st, 0x4003u, 2u, 0x5020u + i, pkt, (uint32_t)(9u + plen));
        assert(tc.last_op == QCOM_TFTP_ERROR && tc.last_err == 1u);
        assert(tc.last_local_port >= QCOM_TFTP_TRANSFER_PORT_BASE);
    }
    assert(st.ro_miss_count == 4u && st.rw_probe_miss_count == 1u);
    assert(strcmp(st.ro_miss_paths[(st.ro_miss_head + 2u) % 3u], "d.mbn") == 0);

    /* Case-insensitive RFC2347 + Qualcomm OACK: WRQ with BLKSIZE/WSIZE, RRQ with blksize/tsize/RSIZE/WSIZE. */
    const uint8_t wrq_opt[] = {
        0, QCOM_TFTP_WRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'o', 'p', 't', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0,
        'B', 'L', 'K', 'S', 'I', 'Z', 'E', 0, '1', '0', '2', '4', 0,
        'W', 'S', 'I', 'Z', 'E', 0, '8', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5030u, wrq_opt, (uint32_t)sizeof(wrq_opt));
    assert(tc.last_op == QCOM_TFTP_OACK);
    assert(tc.last_local_port >= QCOM_TFTP_TRANSFER_PORT_BASE);
    const char *expected_woack = "blksize\0""1024\0""wsize\0""1\0";
    assert(tc.last_len == 2u + 21u && memcmp(tc.last_pkt + 2u, expected_woack, 21u) == 0);
    const uint8_t opt_data[] = { 0, QCOM_TFTP_DATA, 0, 1, '1', '2', '3', '4', '5' };
    qcom_tftp_receive(&st, tc.last_local_port, 2u, 0x5030u, opt_data, (uint32_t)sizeof(opt_data));
    assert(tc.last_op == QCOM_TFTP_ACK && tc.last_blk == 1u);

    const uint8_t rrq_opt[] = {
        0, QCOM_TFTP_RRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'o', 'p', 't', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0,
        'b', 'l', 'k', 's', 'i', 'z', 'e', 0, '1', '0', '2', '4', 0,
        't', 'i', 'm', 'e', 'o', 'u', 't', 'm', 's', 0, '2', '5', '0', '0', 0,
        't', 's', 'i', 'z', 'e', 0, '0', 0,
        'R', 'S', 'I', 'Z', 'E', 0, '3', 0,
        'S', 'E', 'E', 'K', 0, '1', 0,
        'W', 'S', 'I', 'Z', 'E', 0, '4', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5031u, rrq_opt, (uint32_t)sizeof(rrq_opt));
    assert(tc.last_op == QCOM_TFTP_OACK);
    /* Standard RFSA order: blksize, timeoutms, tsize (=5), wsize (=1), rsize (=3), seek (=1). */
    const char *expected_roack = "blksize\0""1024\0""timeoutms\0""2500\0""tsize\0""5\0""wsize\0""1\0""rsize\0""3\0""seek\0""1\0";
    assert(tc.last_len == 2u + 59u && memcmp(tc.last_pkt + 2u, expected_roack, 59u) == 0);
    /* ACK 0 must emit DATA block 1 with bytes [1..3] ("234"), truncated by rsize=3 and seek=1. */
    uint32_t rrq_port = tc.last_local_port;
    const uint8_t ack0[] = { 0, QCOM_TFTP_ACK, 0, 0 };
    qcom_tftp_receive(&st, rrq_port, 2u, 0x5031u, ack0, (uint32_t)sizeof(ack0));
    assert(tc.last_op == QCOM_TFTP_DATA && tc.last_blk == 1u);
    assert(tc.last_len == 4u + 3u && memcmp(tc.last_pkt + 4u, "234", 3u) == 0);
    /* Re-issuing RRQ from same (peer_node, peer_port) must reclaim the exact same slot. */
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5031u, rrq_opt, (uint32_t)sizeof(rrq_opt));
    assert(tc.last_op == QCOM_TFTP_OACK && tc.last_local_port == rrq_port);

    /* RRQ with rsize=0 must omit rsize from OACK and serve the entire file (matching fuxi_tftp.h). */
    const uint8_t rrq_rsize0[] = {
        0, QCOM_TFTP_RRQ,
        '/', 'r', 'e', 'a', 'd', 'w', 'r', 'i', 't', 'e', '/', 'o', 'p', 't', '.', 'b', 'i', 'n', 0,
        'o', 'c', 't', 'e', 't', 0,
        'b', 'l', 'k', 's', 'i', 'z', 'e', 0, '1', '0', '2', '4', 0,
        't', 's', 'i', 'z', 'e', 0, '0', 0,
        'r', 's', 'i', 'z', 'e', 0, '0', 0
    };
    qcom_tftp_receive(&st, 0x4003u, 2u, 0x5032u, rrq_rsize0, (uint32_t)sizeof(rrq_rsize0));
    assert(tc.last_op == QCOM_TFTP_OACK);
    const char *expected_r0 = "blksize\0""1024\0""tsize\0""5\0";
    assert(tc.last_len == 2u + 21u && memcmp(tc.last_pkt + 2u, expected_r0, 21u) == 0);
    uint32_t r0_port = tc.last_local_port;
    qcom_tftp_receive(&st, r0_port, 2u, 0x5032u, ack0, (uint32_t)sizeof(ack0));
    assert(tc.last_op == QCOM_TFTP_DATA && tc.last_blk == 1u);
    assert(tc.last_len == 4u + 5u && memcmp(tc.last_pkt + 4u, "12345", 5u) == 0);
    nuwa_tftp_ram_destroy(&tc.ov);
}

int main(void) {
    test_mp_assign_validator();
    test_loc_builders_and_parser();
    test_gnss_sleep_gate();
    test_qmi_resp_ok_and_backoff();
    test_rmtfs_path_mapping();
    test_dms_set_op_mode_builder();
    test_tftp_rel_mapping();
    test_tftp_ram_overlay_and_candidates();
    printf("test_nuwa_baseband_phase2_host: PASS\n");
    return 0;
}

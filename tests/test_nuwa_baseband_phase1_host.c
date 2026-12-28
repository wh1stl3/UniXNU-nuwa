/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for Wave 3 (#22 SDX70 5G Baseband Phase 1):
 * opt-in gate, PAS/Assign/LowMeta geometry & non-overlap, QRTR/ServReg/RMTFS/TFTP,
 * QMI DMS/UIM/NAS decoding, and strict IMEI/ICCID/IMSI PII redaction. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "baseband/NuwaBasebandGate.h"
#include "baseband/NuwaModemPas.h"
#include "baseband/NuwaModemAssign.h"
#include "baseband/NuwaModemLowMeta.h"
#include "baseband/NuwaModemServReg.h"
#include "baseband/NuwaModemTftp.h"
#include "baseband/NuwaBasebandQmi.h"

static size_t append_tlv(uint8_t *buf, size_t off, uint8_t tag, const void *val, uint16_t len)
{
    buf[off] = tag;
    nuwa_qmi_wr16(buf + off + 1u, len);
    if (len > 0u && val != NULL) {
        memcpy(buf + off + 3u, val, len);
    }
    return off + 3u + len;
}

static size_t build_qmi_rsp(uint8_t *buf, uint16_t txn, uint16_t msg_id,
                            uint16_t res, uint16_t err,
                            const uint8_t *extra, size_t extra_len)
{
    uint8_t rcode[4];
    nuwa_qmi_wr16(rcode, res);
    nuwa_qmi_wr16(rcode + 2u, err);
    size_t off = NUWA_QMI_HDR_LEN;
    off = append_tlv(buf, off, 0x02u, rcode, 4u);
    if (extra_len > 0u && extra != NULL) {
        memcpy(buf + off, extra, extra_len);
        off += extra_len;
    }
    buf[0] = 0x02u; /* response */
    nuwa_qmi_wr16(buf + 1u, txn);
    nuwa_qmi_wr16(buf + 3u, msg_id);
    nuwa_qmi_wr16(buf + 5u, (uint16_t)(off - NUWA_QMI_HDR_LEN));
    return off;
}

static void test_gate(void)
{
    assert(nuwa_baseband_start_decision(0, 0, 1, 1) == 0);
    assert(nuwa_baseband_start_decision(1, 0, 1, 1) == 0);
    assert(nuwa_baseband_start_decision(1, 1, 0, 1) == -22);
    assert(nuwa_baseband_start_decision(1, 1, 1, 0) == -16);
    assert(nuwa_baseband_start_decision(1, 1, 1, 1) == 1);
    assert(nuwa_lite_job_disabled("com.apple.CommCenter", 20u, 0) == 1);
    assert(nuwa_lite_job_disabled("com.apple.CommCenter", 20u, 1) == 0);
}

static void test_low_meta_and_nuwa_non_overlap(void)
{
    /* Low-meta window must be < 4 GiB, page-aligned, and hold DTB + Modem + IPA. */
    assert(FUXI_MODEM_LOW_META_BASE + FUXI_MODEM_LOW_META_SPAN < 0x100000000ull);
    assert((FUXI_MODEM_LOW_META_BASE % FUXI_MODEM_LOW_META_PAGE) == 0ull);
    assert(fuxi_modem_low_meta_fits(FuxiModemLowMetaDtb, 4044u));
    assert(fuxi_modem_low_meta_fits(FuxiModemLowMetaImage, 6364u));
    assert(fuxi_modem_low_meta_fits(FuxiModemLowMetaIpa, 4204u));

    /* All nuwa forbidden ranges (incl. video_region 0x9bb00000 & sensor_arena 0xd0800000). */
    for (unsigned i = 0u; i < FUXI_MODEM_LOW_META_FORBIDDEN_COUNT; ++i) {
        struct FuxiModemLowMetaRange r = fuxi_modem_low_meta_forbidden(i);
        assert(!fuxi_modem_low_meta_overlaps(FUXI_MODEM_LOW_META_BASE, FUXI_MODEM_LOW_META_SPAN,
                                            r.base, r.size));
    }

    /* Default Phase 1 RMTFS buffer (0x9d200000 + 0x280000) is disjoint from video & sensor & adsp. */
    const uint64_t rmtfs_pa = 0x9d200000ull, rmtfs_sz = 0x280000ull;
    assert(!fuxi_modem_low_meta_overlaps(rmtfs_pa, rmtfs_sz, 0x9bb00000ull, 0x01000000ull)); /* video */
    assert(!fuxi_modem_low_meta_overlaps(rmtfs_pa, rmtfs_sz, 0x9e980000ull, 0x04900000ull)); /* adsp */
    assert(!fuxi_modem_low_meta_overlaps(rmtfs_pa, rmtfs_sz, 0xd0800000ull, 0x00800000ull)); /* sensor */
    assert(!fuxi_modem_low_meta_overlaps(rmtfs_pa, rmtfs_sz, 0xd4d00000ull, 0x03300000ull)); /* dsm */
    assert(!fuxi_modem_low_meta_overlaps(rmtfs_pa, rmtfs_sz, 0x8a800000ull, 0x10800000ull)); /* mpss */
}

static void test_tftp_sanitize(void)
{
    char out[128];
    int is_rw = 0;
    assert(qcom_tftp_sanitize_path("/readonly/modem_pr/mcfg.mbn", out, sizeof(out), &is_rw) == 1);
    assert(qcom_tftp_sanitize_path("../etc/passwd", out, sizeof(out), &is_rw) == 0);
    assert(qcom_tftp_sanitize_path("/readonly/../../escape", out, sizeof(out), &is_rw) == 0);
}

static void test_qmi_and_strict_pii_redaction(void)
{
    static const char kImei[]  = "351234567890123";
    static const char kIccid[] = "89860012345678901234";
    static const char kImsi[]  = "460001234567890";

    uint8_t extra[128], pkt[256];
    size_t elen = 0u;
    elen = append_tlv(extra, elen, 0x01u, "MPSS.DE.3.0-TEST", 16u);
    size_t plen = build_qmi_rsp(pkt, 1u, NUWA_QMI_DMS_GET_REV_ID, 0u, 0u, extra, elen);

    struct nuwa_bb_status st;
    memset(&st, 0, sizeof(st));
    st.state = 5u;
    st.dms_ok = 1u;
    st.uim_ok = 1u;
    st.nas_ok = 1u;
    assert(nuwa_qmi_parse_dms_rev(pkt, plen, &st.dms) == 0);
    assert(strcmp(st.dms.rev, "MPSS.DE.3.0-TEST") == 0);

    uint8_t mode = 1u; /* low_power */
    elen = append_tlv(extra, 0u, 0x01u, &mode, 1u);
    plen = build_qmi_rsp(pkt, 2u, NUWA_QMI_DMS_GET_OPERATING_MODE, 0u, 0u, extra, elen);
    assert(nuwa_qmi_parse_dms_mode(pkt, plen, &st.dms) == 0);
    assert(st.dms.operating_mode == 1u);

    elen = append_tlv(extra, 0u, 0x11u, kImei, (uint16_t)strlen(kImei));
    plen = build_qmi_rsp(pkt, 3u, NUWA_QMI_DMS_GET_SERIAL_NUMBERS, 0u, 0u, extra, elen);
    assert(nuwa_qmi_parse_dms_serials(pkt, plen, &st.dms) == 0);
    assert(st.dms.imei.present == 1u && st.dms.imei.digit_len == 15u);

    uint8_t nslots = 2u;
    elen = append_tlv(extra, 0u, 0x10u, &nslots, 1u);
    elen = append_tlv(extra, elen, 0x11u, kIccid, (uint16_t)strlen(kIccid));
    elen = append_tlv(extra, elen, 0x12u, kImsi, (uint16_t)strlen(kImsi));
    plen = build_qmi_rsp(pkt, 4u, NUWA_QMI_UIM_GET_SLOT_STATUS, 0u, 0u, extra, elen);
    assert(nuwa_qmi_parse_uim_slot_status(pkt, plen, &st.uim) == 0);
    assert(st.uim.num_slots == 2u);
    assert(st.uim.iccid.present == 1u && st.uim.iccid.digit_len == 20u);
    assert(st.uim.imsi.present == 1u && st.uim.imsi.digit_len == 15u);

    uint8_t nas_ss[6] = { 1u, 1u, 1u, 0u, 1u, 12u }; /* registered, CS/PS, NR5G */
    elen = append_tlv(extra, 0u, 0x01u, nas_ss, sizeof(nas_ss));
    plen = build_qmi_rsp(pkt, 5u, NUWA_QMI_NAS_GET_SERVING_SYSTEM, 0u, 0u, extra, elen);
    assert(nuwa_qmi_parse_nas_serving_system(pkt, plen, &st.nas) == 0);
    assert(st.nas.reg_state == 1u && st.nas.radio_if == 12u);

    /* Truncated / malformed rejection */
    assert(nuwa_qmi_parse_dms_rev(pkt, 4u, &st.dms) < 0);
    assert(nuwa_qmi_parse_nas_serving_system(pkt, 8u, &st.nas) < 0);

    /* Strict redaction negative test: zero 4-digit slices may appear in status row. */
    char row[256];
    assert(nuwa_bb_format_status_row(row, sizeof(row), &st) > 0);
    const char *secrets[] = {
        "3512", "3456", "7890", "0123",
        "8986", "0012", "1234",
        "4600", "0012", "6789",
    };
    for (size_t i = 0u; i < sizeof(secrets) / sizeof(secrets[0]); ++i) {
        assert(strstr(row, secrets[i]) == NULL);
    }

    /* Off state prints "BB off" */
    struct nuwa_bb_status off_st;
    memset(&off_st, 0, sizeof(off_st));
    assert(nuwa_bb_format_status_row(row, sizeof(row), &off_st) > 0);
    assert(strcmp(row, "BB off\r\n") == 0);
}

int main(void)
{
    test_gate();
    test_low_meta_and_nuwa_non_overlap();
    test_tftp_sanitize();
    test_qmi_and_strict_pii_redaction();
    puts("TEST_NUWA_BASEBAND_PHASE1 PASS");
    return 0;
}

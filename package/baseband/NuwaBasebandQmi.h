/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaBasebandQmi.h — Pure C11 read-only QMI v1 message builders & decoders
 * for SDX70 Phase 1 (DMS, UIM, NAS) with STRICT PII redaction.
 *
 * Security invariant: IMEI, MEID, ICCID, and IMSI digit payloads are NEVER
 * copied into log/status strings or retained beyond presence + digit length.
 */
#ifndef NUWA_BASEBAND_QMI_H
#define NUWA_BASEBAND_QMI_H

#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif
#include <string.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* QMI Service IDs */
#define NUWA_QMI_SVC_DMS 0x02u
#define NUWA_QMI_SVC_NAS 0x03u
#define NUWA_QMI_SVC_UIM 0x0bu

/* QMI Message IDs (read-only queries only) */
#define NUWA_QMI_DMS_GET_REV_ID         0x0023u
#define NUWA_QMI_DMS_GET_SERIAL_NUMBERS 0x0025u
#define NUWA_QMI_DMS_GET_OPERATING_MODE 0x002du
#define NUWA_QMI_DMS_SET_OPERATING_MODE 0x002eu

#define NUWA_QMI_UIM_GET_CARD_STATUS    0x002fu
#define NUWA_QMI_UIM_GET_SLOT_STATUS    0x0047u

#define NUWA_QMI_NAS_GET_SERVING_SYSTEM 0x0024u
#define NUWA_QMI_NAS_GET_SIGNAL_INFO    0x004fu

/* QMI v1 header: ctl_flag(1) + txn_id(2) + msg_id(2) + tlv_len(2) = 7 bytes */
#define NUWA_QMI_HDR_LEN 7u

/* Redacted PII summary — NEVER stores raw digits. */
struct nuwa_bb_pii_meta {
    uint8_t present;
    uint8_t digit_len;
};

struct nuwa_bb_dms_info {
    uint8_t  valid;
    uint8_t  result;        /* 0 = success, non-zero = QMI error */
    uint8_t  operating_mode;/* 0=online, 1=low_power, 5=offline, 0xff=unknown */
    uint8_t  rev_len;
    char     rev[48];       /* firmware revision string (non-PII) */
    struct nuwa_bb_pii_meta imei;
    struct nuwa_bb_pii_meta meid;
};

struct nuwa_bb_uim_info {
    uint8_t  valid;
    uint8_t  result;
    uint8_t  num_cards;
    uint8_t  card_state;    /* 0=absent, 1=present, 2=error */
    uint8_t  app_state;
    uint8_t  num_slots;
    struct nuwa_bb_pii_meta iccid;
    struct nuwa_bb_pii_meta imsi;
};

struct nuwa_bb_nas_info {
    uint8_t  valid;
    uint8_t  result;
    uint8_t  reg_state;     /* 0=not_reg, 1=reg, 2=not_reg_searching, 3=denied */
    uint8_t  cs_attach;
    uint8_t  ps_attach;
    uint8_t  radio_if;      /* 0=none, 4=gsm, 5=umts, 8=lte, 12=nr5g */
    int16_t  rsrp_dbm;
    int16_t  rsrq_db;
};

struct nuwa_bb_status {
    uint32_t state;         /* 0=off, 1=pil, 2=smp2p, 3=glink, 4=qrtr, 5=qmi_ok */
    uint32_t smp_in;
    uint32_t glink_up;
    uint32_t qrtr_up;
    uint32_t dms_ok;
    uint32_t uim_ok;
    uint32_t nas_ok;
    uint32_t err;
    struct nuwa_bb_dms_info dms;
    struct nuwa_bb_uim_info uim;
    struct nuwa_bb_nas_info nas;
};

static inline uint16_t nuwa_qmi_rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline void nuwa_qmi_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

/* Strictly redact a raw PII buffer into {present, digit_len}. */
static inline struct nuwa_bb_pii_meta nuwa_bb_redact_pii(const uint8_t *data, size_t len)
{
    struct nuwa_bb_pii_meta m = { 0u, 0u };
    if (!data || len == 0u) {
        return m;
    }
    size_t n = 0u;
    for (size_t i = 0u; i < len && n < 255u; ++i) {
        if (data[i] != 0u) {
            ++n;
        }
    }
    if (n > 0u) {
        m.present = 1u;
        m.digit_len = (uint8_t)n;
    }
    return m;
}

/* Build a minimal 7-byte QMI v1 request (no TLVs). */
static inline size_t nuwa_qmi_build_req(uint8_t *out, size_t cap,
                                        uint16_t txn_id, uint16_t msg_id)
{
    if (!out || cap < NUWA_QMI_HDR_LEN) {
        return 0u;
    }
    out[0] = 0x00u; /* ctl_flag: request */
    nuwa_qmi_wr16(out + 1u, txn_id);
    nuwa_qmi_wr16(out + 3u, msg_id);
    nuwa_qmi_wr16(out + 5u, 0u); /* tlv_len */
    return NUWA_QMI_HDR_LEN;
}

/* Build QMI_DMS_SET_OPERATING_MODE (0x002e) with TLV 0x01 (mode: 0=online, 1=low_power, 5=persist_lpm). */
static inline size_t nuwa_qmi_build_dms_set_op_mode(uint8_t *out, size_t cap,
                                                    uint16_t txn_id, uint8_t mode)
{
    if (!out || cap < NUWA_QMI_HDR_LEN + 4u) {
        return 0u;
    }
    out[0] = 0x00u; /* ctl_flag: request */
    nuwa_qmi_wr16(out + 1u, txn_id);
    nuwa_qmi_wr16(out + 3u, NUWA_QMI_DMS_SET_OPERATING_MODE);
    nuwa_qmi_wr16(out + 5u, 4u); /* tlv_len */
    out[7] = 0x01u; /* TLV type: operating_mode */
    nuwa_qmi_wr16(out + 8u, 1u); /* TLV len */
    out[10] = mode;
    return NUWA_QMI_HDR_LEN + 4u;
}

/* Validate QMI v1 response header & extract TLV result code (TLV 0x02). */
static inline int nuwa_qmi_check_rsp(const uint8_t *buf, size_t len,
                                     uint16_t expect_msg_id,
                                     uint16_t *out_tlv_len,
                                     uint16_t *out_err)
{
    if (!buf || len < NUWA_QMI_HDR_LEN) {
        return -1;
    }
    if (buf[0] != 0x02u) { /* response */
        return -2;
    }
    const uint16_t msg_id = nuwa_qmi_rd16(buf + 3u);
    const uint16_t tlv_len = nuwa_qmi_rd16(buf + 5u);
    if (msg_id != expect_msg_id || (size_t)tlv_len + NUWA_QMI_HDR_LEN > len) {
        return -3;
    }
    if (out_tlv_len) *out_tlv_len = tlv_len;
    if (out_err) *out_err = 0u;

    size_t off = NUWA_QMI_HDR_LEN;
    const size_t end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -4;
        if (t == 0x02u && l >= 4u) {
            const uint16_t res = nuwa_qmi_rd16(buf + off);
            const uint16_t err = nuwa_qmi_rd16(buf + off + 2u);
            if (out_err) *out_err = err;
            return res == 0u ? 0 : 1;
        }
        off += l;
    }
    return -5;
}

static inline int nuwa_qmi_parse_dms_rev(const uint8_t *buf, size_t len,
                                         struct nuwa_bb_dms_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_DMS_GET_REV_ID, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x01u && l > 0u) {
            size_t n = l < sizeof(out->rev) - 1u ? l : sizeof(out->rev) - 1u;
            for (size_t i = 0u; i < n; ++i) {
                char c = (char)buf[off + i];
                out->rev[i] = (c >= 0x20 && c <= 0x7e) ? c : '?';
            }
            out->rev[n] = '\0';
            out->rev_len = (uint8_t)n;
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_dms_mode(const uint8_t *buf, size_t len,
                                          struct nuwa_bb_dms_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_DMS_GET_OPERATING_MODE, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    out->operating_mode = 0xffu;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x01u && l >= 1u) {
            out->operating_mode = buf[off];
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_dms_serials(const uint8_t *buf, size_t len,
                                             struct nuwa_bb_dms_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_DMS_GET_SERIAL_NUMBERS, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x10u) { /* MEID — redact immediately */
            out->meid = nuwa_bb_redact_pii(buf + off, l);
        } else if (t == 0x11u) { /* IMEI — redact immediately */
            out->imei = nuwa_bb_redact_pii(buf + off, l);
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_uim_card_status(const uint8_t *buf, size_t len,
                                                 struct nuwa_bb_uim_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_UIM_GET_CARD_STATUS, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x10u && l >= 9u) {
            /* index_gw(2), index_1x(2), num_cards(1), [card_state(1), upin_state(1), ..., num_apps(1)] */
            out->num_cards = buf[off + 4u];
            if (out->num_cards > 0u) {
                out->card_state = buf[off + 5u];
                if (l >= 14u && buf[off + 11u] > 0u) {
                    out->app_state = buf[off + 13u];
                }
            }
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_uim_slot_status(const uint8_t *buf, size_t len,
                                                 struct nuwa_bb_uim_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_UIM_GET_SLOT_STATUS, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x10u && l >= 1u) {
            out->num_slots = buf[off];
        } else if (t == 0x11u) { /* ICCID TLV — redact immediately if present */
            out->iccid = nuwa_bb_redact_pii(buf + off, l);
        } else if (t == 0x12u) { /* IMSI TLV — redact immediately if present */
            out->imsi = nuwa_bb_redact_pii(buf + off, l);
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_nas_serving_system(const uint8_t *buf, size_t len,
                                                    struct nuwa_bb_nas_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_NAS_GET_SERVING_SYSTEM, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x01u && l >= 5u) {
            out->reg_state = buf[off];
            out->cs_attach = buf[off + 1u];
            out->ps_attach = buf[off + 2u];
            if (buf[off + 4u] > 0u && l >= 6u) {
                out->radio_if = buf[off + 5u];
            }
        }
        off += l;
    }
    return 0;
}

static inline int nuwa_qmi_parse_nas_signal_info(const uint8_t *buf, size_t len,
                                                 struct nuwa_bb_nas_info *out)
{
    uint16_t tlv_len = 0u, err = 0u;
    int rc = nuwa_qmi_check_rsp(buf, len, NUWA_QMI_NAS_GET_SIGNAL_INFO, &tlv_len, &err);
    if (!out || rc < 0) return -1;
    out->valid = 1u;
    out->result = (uint8_t)(rc == 0 ? 0u : (err ? err : 1u));
    if (rc != 0) return 1;
    size_t off = NUWA_QMI_HDR_LEN, end = NUWA_QMI_HDR_LEN + tlv_len;
    while (off + 3u <= end) {
        const uint8_t t = buf[off];
        const uint16_t l = nuwa_qmi_rd16(buf + off + 1u);
        off += 3u;
        if (off + l > end) return -1;
        if (t == 0x14u && l >= 6u) { /* LTE signal info: rssi(1), rsrq(1), rsrp(2) */
            out->rsrq_db = (int16_t)(int8_t)buf[off + 1u];
            out->rsrp_dbm = (int16_t)nuwa_qmi_rd16(buf + off + 2u);
        } else if (t == 0x17u && l >= 4u) { /* 5G NR signal info: rsrp(2), snr(2) */
            out->rsrp_dbm = (int16_t)nuwa_qmi_rd16(buf + off);
        }
        off += l;
    }
    return 0;
}

/* Format strictly redacted BB status row for COM5 `status`. */
static inline int nuwa_bb_format_status_row(char *buf, size_t cap,
                                            const struct nuwa_bb_status *st)
{
    if (!buf || cap == 0u) return 0;
    if (!st || st->state == 0u) {
        return snprintf(buf, cap, "BB off\r\n");
    }
    return snprintf(
        buf, cap,
        "BB st=%u smp=0x%x glink=%u qrtr=%u dms=%u(m=%u,imei=%u:%u) uim=%u(c=%u,s=%u,iccid=%u:%u,imsi=%u:%u) nas=%u(r=%u,rat=%u) err=%u\r\n",
        st->state, st->smp_in, st->glink_up, st->qrtr_up,
        st->dms_ok, (unsigned)st->dms.operating_mode,
        (unsigned)st->dms.imei.present, (unsigned)st->dms.imei.digit_len,
        st->uim_ok, (unsigned)st->uim.card_state, (unsigned)st->uim.num_slots,
        (unsigned)st->uim.iccid.present, (unsigned)st->uim.iccid.digit_len,
        (unsigned)st->uim.imsi.present, (unsigned)st->uim.imsi.digit_len,
        st->nas_ok, (unsigned)st->nas.reg_state, (unsigned)st->nas.radio_if,
        st->err);
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_BASEBAND_QMI_H */

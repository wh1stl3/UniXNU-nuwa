/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaBasebandLoc.h — Pure C11 helpers for Wave 3 (#22):
 *   1. QMI LOC (service 0x10) on-demand GNSS request builders & position/SV TLV parsers.
 *      Security invariant: raw lat/lon coordinates are NEVER formatted into logs/status.
 *   2. Sleep-safe on-demand GNSS gating (START only when screen is on AND requested;
 *      immediate STOP on screen-off/idle so GNSS never wakes the SoC during deep sleep).
 *   3. SM8550 SDX70 MP_ASSIGN & PAS SMC argument-pack validators.
 */
#ifndef NUWA_BASEBAND_LOC_H
#define NUWA_BASEBAND_LOC_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef __cplusplus
#include <stdbool.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* QMI LOC Service & Message IDs (Kerfand fuxi_modem.c / QMI LOC v2). */
#define NUWA_QMI_SVC_LOC               0x10u
#define NUWA_QMI_LOC_REG_EVENTS_REQ    0x0021u
#define NUWA_QMI_LOC_START_REQ         0x0022u
#define NUWA_QMI_LOC_STOP_REQ          0x0023u
#define NUWA_QMI_LOC_POSITION_IND      0x0024u
#define NUWA_QMI_LOC_SV_INFO_IND       0x0025u
#define NUWA_QMI_LOC_INJECT_UTC_REQ    0x0038u
#define NUWA_QMI_LOC_SET_OP_MODE_REQ   0x004Au

#define NUWA_QMI_LOC_EVENT_POS_BIT     (1ull << 0)
#define NUWA_QMI_LOC_EVENT_SV_BIT      (1ull << 1)
#define NUWA_QMI_LOC_OP_STANDALONE     4u

/* SM8550 SDX70 SMC IDs & MP_ASSIGN constants. */
#define NUWA_SMC_MP_ASSIGN_CMD         0x42000c16ull
#define NUWA_SMC_MP_ASSIGN_ARGINFO     0x00001117u
#define NUWA_SMC_PAS_INIT_IMAGE_CMD    0x42000201ull
#define NUWA_SMC_PAS_MEM_SETUP_CMD     0x42000202ull
#define NUWA_SMC_PAS_AUTH_RESET_CMD    0x42000205ull
#define NUWA_SMC_PAS_SHUTDOWN_CMD      0x42000206ull

typedef struct {
    uint8_t  valid;
    uint8_t  session_status; /* 0 = success, 1 = in_progress, 2 = general_failure */
    uint8_t  sv_used;
    uint8_t  sv_visible;
    uint32_t tech_mask;
    uint32_t hacc_mm;
    uint32_t vacc_mm;
    uint64_t utc_ms;
    int32_t  lat_e7;         /* Host-decoded; stored binary only, NEVER printed */
    int32_t  lon_e7;         /* Host-decoded; stored binary only, NEVER printed */
    uint64_t lat_bits;       /* Raw IEEE-754 double bits (kernel-safe, NEVER printed) */
    uint64_t lon_bits;       /* Raw IEEE-754 double bits (kernel-safe, NEVER printed) */
    uint32_t hacc_bits;      /* Raw IEEE-754 float bits (kernel-safe) */
    uint32_t vacc_bits;      /* Raw IEEE-754 float bits (kernel-safe) */
} NuwaGnssFix;

typedef struct {
    uint8_t loc_ready;
    uint8_t screen_on;
    uint8_t client_active;
    uint8_t streaming;
} NuwaGnssGate;

static inline void nuwa_loc_wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void nuwa_loc_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static inline void nuwa_loc_wr64(uint8_t *p, uint64_t v) {
    nuwa_loc_wr32(p, (uint32_t)(v & 0xffffffffull));
    nuwa_loc_wr32(p + 4u, (uint32_t)(v >> 32));
}

static inline uint16_t nuwa_loc_rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t nuwa_loc_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t nuwa_loc_rd64(const uint8_t *p) {
    return (uint64_t)nuwa_loc_rd32(p) | ((uint64_t)nuwa_loc_rd32(p + 4u) << 32);
}

static inline size_t nuwa_loc_build_hdr(uint8_t *out, size_t cap, uint16_t txn, uint16_t msg_id, uint16_t tlv_len) {
    if (!out || cap < 7u + tlv_len) return 0u;
    out[0] = 0x00u; /* request */
    nuwa_loc_wr16(out + 1u, txn);
    nuwa_loc_wr16(out + 3u, msg_id);
    nuwa_loc_wr16(out + 5u, tlv_len);
    return 7u;
}

/* SM8550+ requires TLV 0x10 ("AFW") and TLV 0x11 (clientType=1) or QMI LOC returns err=48. */
static inline size_t nuwa_loc_build_reg_events(uint8_t *out, size_t cap, uint16_t txn, uint64_t mask) {
    /* TLV 0x01: mask(8B)=11B, TLV 0x10: "AFW"(3B)=6B, TLV 0x11: clientType=1(4B)=7B => 24B */
    if (!nuwa_loc_build_hdr(out, cap, txn, NUWA_QMI_LOC_REG_EVENTS_REQ, 11u + 6u + 7u)) return 0u;
    size_t off = 7u;
    out[off++] = 0x01u; nuwa_loc_wr16(out + off, 8u); off += 2u; nuwa_loc_wr64(out + off, mask); off += 8u;
    out[off++] = 0x10u; nuwa_loc_wr16(out + off, 3u); off += 2u;
    out[off++] = 'A'; out[off++] = 'F'; out[off++] = 'W';
    out[off++] = 0x11u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, 1u); off += 4u;
    return off;
}

static inline size_t nuwa_loc_build_set_op_mode(uint8_t *out, size_t cap, uint16_t txn, uint32_t mode) {
    if (!nuwa_loc_build_hdr(out, cap, txn, NUWA_QMI_LOC_SET_OP_MODE_REQ, 7u)) return 0u;
    out[7] = 0x01u;
    nuwa_loc_wr16(out + 8u, 4u);
    nuwa_loc_wr32(out + 10u, mode);
    return 14u;
}

static inline size_t nuwa_loc_build_inject_utc(uint8_t *out, size_t cap, uint16_t txn, uint64_t utc_ms) {
    /* TLV 0x01: utcMs(8B)=11B, TLV 0x02: uncertaintyMs=10000(4B)=7B, TLV 0x10: source=1 AP(4B)=7B => 25B */
    if (!nuwa_loc_build_hdr(out, cap, txn, NUWA_QMI_LOC_INJECT_UTC_REQ, 11u + 7u + 7u)) return 0u;
    size_t off = 7u;
    out[off++] = 0x01u; nuwa_loc_wr16(out + off, 8u); off += 2u; nuwa_loc_wr64(out + off, utc_ms); off += 8u;
    out[off++] = 0x02u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, 10000u); off += 4u;
    out[off++] = 0x10u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, 1u); off += 4u;
    return off;
}

static inline size_t nuwa_loc_build_start(uint8_t *out, size_t cap, uint16_t txn, uint8_t session_id, uint32_t interval_ms) {
    /* TLV 0x01: sessionId(1B)=4B, TLV 0x10: fixRecurrence=1 PERIODIC(4B)=7B,
     * TLV 0x12: intermediateReportState=1(4B)=7B, TLV 0x13: minInterval(4B)=7B => 25B */
    if (!nuwa_loc_build_hdr(out, cap, txn, NUWA_QMI_LOC_START_REQ, 4u + 7u + 7u + 7u)) return 0u;
    size_t off = 7u;
    out[off++] = 0x01u; nuwa_loc_wr16(out + off, 1u); off += 2u; out[off++] = session_id;
    out[off++] = 0x10u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, 1u); off += 4u;
    out[off++] = 0x12u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, 1u); off += 4u;
    out[off++] = 0x13u; nuwa_loc_wr16(out + off, 4u); off += 2u; nuwa_loc_wr32(out + off, interval_ms); off += 4u;
    return off;
}

static inline size_t nuwa_loc_build_stop(uint8_t *out, size_t cap, uint16_t txn, uint8_t session_id) {
    if (!nuwa_loc_build_hdr(out, cap, txn, NUWA_QMI_LOC_STOP_REQ, 4u)) return 0u;
    out[7] = 0x01u;
    nuwa_loc_wr16(out + 8u, 1u);
    out[10] = session_id;
    return 11u;
}

/* Parses QMI_LOC POSITION_REPORT_IND (0x0024) TLVs safely without UB or unaligned casts. */
static inline int nuwa_loc_parse_pos_ind(const uint8_t *buf, size_t len, NuwaGnssFix *out) {
    if (!buf || !out || len < 7u) return -1;
    if (nuwa_loc_rd16(buf + 3u) != NUWA_QMI_LOC_POSITION_IND) return -2;
    const uint16_t tlv_len = nuwa_loc_rd16(buf + 5u);
    if (7u + (size_t)tlv_len > len) return -3;
    memset(out, 0, sizeof(*out));
    out->session_status = 2u;
    size_t off = 7u;
    const size_t end = 7u + (size_t)tlv_len;
    while (off + 3u <= end) {
        const uint8_t tag = buf[off++];
        const uint16_t sz = nuwa_loc_rd16(buf + off);
        off += 2u;
        if (off + sz > end) return -4;
        const uint8_t *v = buf + off;
        if (tag == 0x01u && sz >= 4u) out->session_status = (uint8_t)(nuwa_loc_rd32(v) & 0xffu);
        else if (tag == 0x10u && sz >= 8u) {
            uint64_t raw = nuwa_loc_rd64(v);
            out->lat_bits = raw;
#ifndef KERNEL
            double d = 0.0;
            memcpy(&d, &raw, sizeof(d));
            if (d >= -90.0 && d <= 90.0) out->lat_e7 = (int32_t)(d * 10000000.0);
#endif
        } else if (tag == 0x11u && sz >= 8u) {
            uint64_t raw = nuwa_loc_rd64(v);
            out->lon_bits = raw;
#ifndef KERNEL
            double d = 0.0;
            memcpy(&d, &raw, sizeof(d));
            if (d >= -180.0 && d <= 180.0) out->lon_e7 = (int32_t)(d * 10000000.0);
#endif
        } else if (tag == 0x12u && sz >= 4u) {
            uint32_t raw = nuwa_loc_rd32(v);
            out->hacc_bits = raw;
#ifndef KERNEL
            float f = 0.0f;
            memcpy(&f, &raw, sizeof(f));
            if (f >= 0.0f && f < 1000000.0f) out->hacc_mm = (uint32_t)(f * 1000.0f);
#endif
        } else if (tag == 0x1cu && sz >= 4u) {
            uint32_t raw = nuwa_loc_rd32(v);
            out->vacc_bits = raw;
#ifndef KERNEL
            float f = 0.0f;
            memcpy(&f, &raw, sizeof(f));
            if (f >= 0.0f && f < 1000000.0f) out->vacc_mm = (uint32_t)(f * 1000.0f);
#endif
        } else if (tag == 0x1eu && sz >= 8u) {
            out->utc_ms = nuwa_loc_rd64(v);
        } else if (tag == 0x23u && sz >= 4u) {
            out->tech_mask = nuwa_loc_rd32(v);
        } else if (tag == 0x2cu && sz >= 1u) {
            out->sv_used = v[0];
        }
        off += sz;
    }
    out->valid = (out->session_status == 0u) ? 1u : 0u;
    return 0;
}

/* Returns: 0 = no-op, 1 = send START, -1 = send STOP. */
static inline int nuwa_gnss_gate_step(NuwaGnssGate *g) {
    if (!g) return 0;
    const uint8_t want = (g->loc_ready && g->screen_on && g->client_active) ? 1u : 0u;
    if (want && !g->streaming) { g->streaming = 1u; return 1; }
    if (!want && g->streaming) { g->streaming = 0u; return -1; }
    return 0;
}

/* Validates a QMI response packet (ctl_flag == 0x02) contains TLV 0x02 with result == 0. */
static inline int nuwa_qmi_resp_ok(const uint8_t *buf, size_t len) {
    if (!buf || len < 7u || buf[0] != 0x02u) return 0;
    const uint16_t tlv_len = nuwa_loc_rd16(buf + 5u);
    if (7u + (size_t)tlv_len > len) return 0;
    size_t off = 7u;
    const size_t end = 7u + (size_t)tlv_len;
    while (off + 3u <= end) {
        const uint8_t tag = buf[off++];
        const uint16_t sz = nuwa_loc_rd16(buf + off);
        off += 2u;
        if (off + sz > end) return 0;
        if (tag == 0x02u && sz >= 4u) {
            return nuwa_loc_rd16(buf + off) == 0u ? 1 : 0;
        }
        off += sz;
    }
    return 0;
}

/* Exponential handshake backoff: screen-off sleeps 60 s (pure IPCC IRQ wakeup);
 * screen-on steps 50 -> 250 -> 1000 -> 5000 ms to eliminate permanent 20 Hz polling. */
static inline uint32_t nuwa_bb_handshake_backoff_ms(uint32_t step, uint32_t display_on) {
    if (!display_on) return 60000u;
    if (step == 0u) return 50u;
    if (step == 1u) return 250u;
    if (step == 2u) return 1000u;
    return 5000u;
}

/* Maps SDX70 MPSS RMTFS paths (/boot/modem_fs1, /boot/modem_fs2, /boot/modem_fsc, /boot/modem_fsg)
 * or GPT names (modemst1, modemst2, fsc, fsg) to RAM copy index [0..3], or -1 if unknown. */
static inline int nuwa_rmtfs_path_to_idx(const char *path) {
    if (!path || !path[0]) return -1;
    static const char *const kPrimary[4] = { "modem_fs1", "modem_fs2", "modem_fsc", "modem_fsg" };
    static const char *const kAlt[4]     = { "modemst1",  "modemst2",  "fsc",       "fsg" };
    for (int i = 0; i < 4; ++i) {
        const size_t l1 = strlen(kPrimary[i]);
        const size_t l2 = strlen(kAlt[i]);
        for (const char *p = path; *p; ++p) {
            if (strncmp(p, kPrimary[i], l1) == 0) return i;
            if (strncmp(p, kAlt[i], l2) == 0) return i;
        }
    }
    return -1;
}

/* Maps sanitized TFTP relative paths (e.g. firmware/image/X, vendor/firmware_mnt/image/X,
 * vendor/firmware/X, firmware/X) to the modem: FAT16 partition path (image/X). */
static inline int nuwa_tftp_rel_to_modem_path(const char *rel, char *out, size_t cap) {
    if (!rel || !rel[0] || !out || cap < 8u) return 0;
    static const char *const kPrefixes[4] = {
        "firmware/image/",
        "vendor/firmware_mnt/image/",
        "vendor/firmware/",
        "firmware/",
    };
    const char *tail = NULL;
    for (unsigned i = 0u; i < 4u; ++i) {
        const size_t plen = strlen(kPrefixes[i]);
        if (strncmp(rel, kPrefixes[i], plen) == 0) {
            tail = rel + plen;
            break;
        }
    }
    if (tail && tail[0]) {
        const size_t tlen = strlen(tail);
        if (6u + tlen + 1u > cap) return 0;
        memcpy(out, "image/", 6u);
        memcpy(out + 6u, tail, tlen + 1u);
        return 1;
    }
    const size_t rlen = strlen(rel);
    if (rlen + 1u > cap) return 0;
    memcpy(out, rel, rlen + 1u);
    return 1;
}

/* Validates SM8550 MP_ASSIGN SMC register layout to prevent the x5=0 TZ reset bug. */
static inline int nuwa_bb_validate_mp_assign_args(uint64_t x0, uint64_t x1, uint64_t x2,
                                                  uint64_t x3, uint64_t x4, uint64_t x5,
                                                  uint64_t base, uint64_t block_bytes) {
    if (x0 != NUWA_SMC_MP_ASSIGN_CMD) return -1;
    if (x1 != NUWA_SMC_MP_ASSIGN_ARGINFO) return -2;
    if (base == 0ull || (base & 0xfffull) != 0ull) return -3;
    if (x2 != base + 64ull) return -4;
    if (x3 != 16ull) return -5;
    if (x4 != base) return -6;
    if (x5 == 0ull || x5 != base + block_bytes) return -7;
    if (block_bytes < 192ull || (block_bytes & 63ull) != 0ull) return -8;
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_BASEBAND_LOC_H */

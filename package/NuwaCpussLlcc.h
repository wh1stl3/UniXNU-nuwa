/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 (Kalama) CPUSS LLCC (SCID 1, 5120 KiB) read-only audit & conditional safe activation.
 *
 * Verified against mainline Linux drivers/soc/qcom/llcc-qcom.c (sm8550_data[]):
 *   - LLCC_CPUSS: slice_id = 1, max_cap = 5120 KiB, priority = 1,
 *     bonus_ways = 0x00ffffff, cache_mode = 0, activate_on_init = true, write_scid_en = true.
 *
 * Safety invariant: APSS DSU-110 traffic is live while XNU runs.
 * - mode 0: off (zero MMIO).
 * - mode 1: read-only 4-bank audit (zero writes).
 * - mode 2: read-only audit first; if SCID 1 is already active ((ACT_STATUS & 3) == 1),
 *           leave hardware untouched (already_active = 1, zero writes).
 *           Only if deactivated ((ACT_STATUS & 3) == 2) and all 4 banks agree,
 *           activate via broadcast (0x25800000) with readback verification. */
#ifndef NUWA_CPUSS_LLCC_H
#define NUWA_CPUSS_LLCC_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NUWA_CPUSS_LLCC_BASE        = 0x25000000u,
    NUWA_CPUSS_LLCC_BANK_STRIDE = 0x00200000u,
    NUWA_CPUSS_LLCC_BROADCAST   = 0x25800000u,
    NUWA_CPUSS_LLCC_BANKS       = 4u,
    NUWA_CPUSS_LLCC_COMMON_OFF  = 0x00034000u,
    NUWA_CPUSS_LLCC_CFG_OFF     = 0x00021000u,
    NUWA_CPUSS_LLCC_VER_MIN     = 0x04010000u,
    NUWA_CPUSS_LLCC_VER_MAX_EX  = 0x06000000u,

    NUWA_CPUSS_LLCC_SLICE       = 1u,
    NUWA_CPUSS_LLCC_CAP_KIB     = 5120u,
    NUWA_CPUSS_LLCC_BONUS_WAYS  = 0x00ffffffu,

    /* SCID 1 registers (LLCC v4.1..v5.x) */
    NUWA_CPUSS_LLCC_ACT_CMD     = 0x00001000u, /* slice_id * 0x1000 */
    NUWA_CPUSS_LLCC_ACT_STATUS  = 0x00001004u,
    NUWA_CPUSS_LLCC_ATTR0       = 0x00021008u, /* cfg + 0x08 + 0 * 8 */
    NUWA_CPUSS_LLCC_ATTR1       = 0x0002100cu, /* cfg + 0x0c + 0 * 8 */
    NUWA_CPUSS_LLCC_BONUS_REG   = 0x00021104u, /* cfg + 0x100 + slice * 4 */
    NUWA_CPUSS_LLCC_WRSC_EN     = 0x00021f20u,

    /* ACT_STATUS low 2 bits */
    NUWA_CPUSS_LLCC_ST_ACTIVE   = 1u,
    NUWA_CPUSS_LLCC_ST_DEACT    = 2u,
    NUWA_CPUSS_LLCC_ACT_EN      = 1u,
};

struct NuwaCpussLlccIo {
    void *cookie;
    int (*read32)(void *cookie, uint64_t phys, uint32_t *out);
    int (*write32)(void *cookie, uint64_t phys, uint32_t val);
    void (*barrier)(void *cookie);
    void (*delay_us)(void *cookie, unsigned us);
};

struct NuwaCpussLlccStatus {
    uint32_t mode;
    uint32_t version;
    uint32_t banks_ok;
    uint32_t act_status;
    uint32_t attr0;
    uint32_t attr1;
    uint32_t bonus_ways;
    uint32_t wrsc_en;
    uint32_t already_active;
    uint32_t activated;
    uint32_t fail_code; /* 0=ok, 1=bad_ver, 2=bank_mismatch, 3=io, 4=act_timeout, 5=bad_mode */
};

static inline void nuwa_cpuss_llcc_run(const struct NuwaCpussLlccIo *io,
                                       uint32_t mode,
                                       struct NuwaCpussLlccStatus *out) {
    if (!out) return;
    *out = (struct NuwaCpussLlccStatus){0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
    out->mode = mode;
    if (mode == 0u || !io || !io->read32) return;
    if (mode > 2u) { out->fail_code = 5u; return; }

    uint32_t ver = 0u;
    if (io->read32(io->cookie, NUWA_CPUSS_LLCC_BASE + NUWA_CPUSS_LLCC_COMMON_OFF, &ver) != 0) {
        out->fail_code = 3u;
        return;
    }
    out->version = ver;
    if (ver < NUWA_CPUSS_LLCC_VER_MIN || ver >= NUWA_CPUSS_LLCC_VER_MAX_EX) {
        out->fail_code = 1u;
        return;
    }

    uint32_t ref_st = 0u, ref_a0 = 0u, ref_a1 = 0u, ref_bw = 0u, ref_wr = 0u;
    for (uint32_t b = 0u; b < NUWA_CPUSS_LLCC_BANKS; ++b) {
        const uint64_t base = (uint64_t)NUWA_CPUSS_LLCC_BASE + (uint64_t)b * NUWA_CPUSS_LLCC_BANK_STRIDE;
        uint32_t st = 0u, a0 = 0u, a1 = 0u, bw = 0u, wr = 0u;
        if (io->read32(io->cookie, base + NUWA_CPUSS_LLCC_ACT_STATUS, &st) != 0 ||
            io->read32(io->cookie, base + NUWA_CPUSS_LLCC_ATTR0, &a0) != 0 ||
            io->read32(io->cookie, base + NUWA_CPUSS_LLCC_ATTR1, &a1) != 0 ||
            io->read32(io->cookie, base + NUWA_CPUSS_LLCC_BONUS_REG, &bw) != 0 ||
            io->read32(io->cookie, base + NUWA_CPUSS_LLCC_WRSC_EN, &wr) != 0) {
            out->fail_code = 3u;
            return;
        }
        if (b == 0u) {
            ref_st = st; ref_a0 = a0; ref_a1 = a1; ref_bw = bw; ref_wr = wr;
        } else if (st != ref_st || a0 != ref_a0 || a1 != ref_a1 || bw != ref_bw || wr != ref_wr) {
            out->fail_code = 2u;
            out->act_status = ref_st;
            out->banks_ok = b;
            return;
        }
    }
    out->banks_ok = NUWA_CPUSS_LLCC_BANKS;
    out->act_status = ref_st;
    out->attr0 = ref_a0;
    out->attr1 = ref_a1;
    out->bonus_ways = ref_bw;
    out->wrsc_en = ref_wr;

    if ((ref_st & 3u) == NUWA_CPUSS_LLCC_ST_ACTIVE) {
        out->already_active = 1u;
        return; /* Never overwrite a live XBL/TZ-activated SCID 1 */
    }
    if (mode == 1u || (ref_st & 3u) != NUWA_CPUSS_LLCC_ST_DEACT || !io->write32) {
        return;
    }

    /* Conditional safe activation of deactivated SCID 1 via broadcast base */
    const uint64_t bc = NUWA_CPUSS_LLCC_BROADCAST;
    if (ref_a1 == 0u && ref_bw == 0u) {
        /* Unprogrammed slice: SM8550 LLCC_CPUSS 5120 KiB, priority=1, cache_mode=0, fixed=0 */
        const uint32_t new_a0 = (1u << 24) | 0u;
        const uint32_t new_a1 = (NUWA_CPUSS_LLCC_CAP_KIB << 12) | 0u;
        if (io->write32(io->cookie, bc + NUWA_CPUSS_LLCC_ATTR0, new_a0) != 0 ||
            io->write32(io->cookie, bc + NUWA_CPUSS_LLCC_ATTR1, new_a1) != 0 ||
            io->write32(io->cookie, bc + NUWA_CPUSS_LLCC_BONUS_REG, NUWA_CPUSS_LLCC_BONUS_WAYS) != 0 ||
            io->write32(io->cookie, bc + NUWA_CPUSS_LLCC_WRSC_EN, ref_wr | (1u << NUWA_CPUSS_LLCC_SLICE)) != 0) {
            out->fail_code = 3u;
            return;
        }
        out->attr0 = new_a0;
        out->attr1 = new_a1;
        out->bonus_ways = NUWA_CPUSS_LLCC_BONUS_WAYS;
        out->wrsc_en = ref_wr | (1u << NUWA_CPUSS_LLCC_SLICE);
    }
    if (io->barrier) io->barrier(io->cookie);
    if (io->write32(io->cookie, bc + NUWA_CPUSS_LLCC_ACT_CMD, NUWA_CPUSS_LLCC_ACT_EN) != 0) {
        out->fail_code = 3u;
        return;
    }
    if (io->barrier) io->barrier(io->cookie);

    for (unsigned i = 0u; i < 50u; ++i) {
        uint32_t st = 0u;
        if (io->read32(io->cookie, NUWA_CPUSS_LLCC_BASE + NUWA_CPUSS_LLCC_ACT_STATUS, &st) == 0 &&
            (st & 3u) == NUWA_CPUSS_LLCC_ST_ACTIVE) {
            out->act_status = st;
            out->activated = 1u;
            return;
        }
        if (io->delay_us) io->delay_us(io->cookie, 100u);
    }
    out->fail_code = 4u;
}

#ifdef __cplusplus
}
#endif

#endif

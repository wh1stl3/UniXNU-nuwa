/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C SM8550 (nuwa) UFSHCI 4.0 UTRIACR (0x4C) interrupt coalescing, dynamic
 * UTRD DW0 bit-24 (I) gating, and UniPro DME / WriteBooster telemetry formatting.
 * Shared between ShengUfs and host ASan+UBSan unit tests. Zero MMIO access. */
#ifndef NUWA_UFS_TELEMETRY_CORE_H
#define NUWA_UFS_TELEMETRY_CORE_H

#include <stddef.h>
#include <stdint.h>
#ifndef KERNEL
#include <stdio.h>
#endif

#define NUWA_UFS_UTRIACR_IAEN   (1u << 31)
#define NUWA_UFS_UTRIACR_IAPWEN (1u << 24)
#define NUWA_UFS_UTRIACR_CTR    (1u << 16)
#define NUWA_UFS_UTRIACR_IACTH_SHIFT 8u
#define NUWA_UFS_UTRIACR_IACTH_MASK  0x1fu
#define NUWA_UFS_UTRIACR_IATOVAL_MASK 0xffu

#define NUWA_UFS_DME_PA_ACTIVE_TX_LANES 0x1560u
#define NUWA_UFS_DME_PA_TX_GEAR         0x1568u
#define NUWA_UFS_DME_PA_HS_SERIES       0x156au
#define NUWA_UFS_DME_PA_PWR_MODE        0x1571u
#define NUWA_UFS_DME_PA_ACTIVE_RX_LANES 0x1580u
#define NUWA_UFS_DME_PA_RX_GEAR         0x1583u

#define NUWA_UFS_IACR_DEFAULT_THRESH    4u
#define NUWA_UFS_IACR_DEFAULT_TOVAL     1u /* 1 * 40 us = 40 us */

/* Encode UTRIACR (0x4C) register value.
 * Safety invariant: IATOVAL == 0 is forbidden (pure count mode can stall tail I/O). */
static inline uint32_t nuwa_ufs_utriacr_encode(int enable, uint32_t iacth, uint32_t iatoval) {
    if (!enable || iatoval == 0u) return 0u;
    if (iacth < 1u) iacth = 1u;
    if (iacth > NUWA_UFS_UTRIACR_IACTH_MASK) iacth = NUWA_UFS_UTRIACR_IACTH_MASK;
    if (iatoval > NUWA_UFS_UTRIACR_IATOVAL_MASK) iatoval = NUWA_UFS_UTRIACR_IATOVAL_MASK;
    return NUWA_UFS_UTRIACR_IAEN |
           NUWA_UFS_UTRIACR_IAPWEN |
           NUWA_UFS_UTRIACR_CTR |
           ((iacth & NUWA_UFS_UTRIACR_IACTH_MASK) << NUWA_UFS_UTRIACR_IACTH_SHIFT) |
           (iatoval & NUWA_UFS_UTRIACR_IATOVAL_MASK);
}

/* Dynamic UTRD DW0 bit-24 (I = interrupt-on-completion, bypasses UTRIACR when 1).
 * Low-QD / sync / mgmt / panic commands always set I=1 for 0 us latency penalty;
 * only high-QD async/batch commands clear I=0 to coalesce through UTRIACR. */
static inline int nuwa_ufs_cmd_immediate_irq(int iacr_enabled, int is_sync, int is_panic,
                                             uint32_t busy_slots, uint32_t thresh) {
    if (!iacr_enabled || is_sync || is_panic) return 1;
    if (thresh < 1u) thresh = 1u;
    return (busy_slots < thresh) ? 1 : 0;
}

struct nuwa_ufs_link_snap {
    uint32_t valid_mask; /* bit0=tx_lanes bit1=rx_lanes bit2=tx_gear bit3=rx_gear bit4=hs_series bit5=pwr_mode */
    uint32_t tx_lanes;
    uint32_t rx_lanes;
    uint32_t tx_gear;
    uint32_t rx_gear;
    uint32_t hs_series;
    uint32_t pwr_mode;
};

static inline int nuwa_ufs_dme_val_ok(uint32_t val) {
    return val != 0xffffffffu && (val & 0xffff0000u) != 0xffff0000u;
}

static inline const char *nuwa_ufs_hs_series_str(uint32_t valid, uint32_t series) {
    if (!valid) return "?";
    if (series == 1u) return "A";
    if (series == 2u) return "B";
    return "?";
}

static inline char nuwa_ufs_pwr_prefix(uint32_t valid, uint32_t pwr_mode, int is_rx) {
    if (!valid) return '?';
    uint32_t m = is_rx ? ((pwr_mode >> 4) & 0xfu) : (pwr_mode & 0xfu);
    if (m == 1u || m == 4u) return 'H'; /* FAST_MODE / FASTAUTO_MODE (HS) */
    if (m == 2u || m == 5u) return 'P'; /* SLOW_MODE / SLOWAUTO_MODE (PWM) */
    return '?';
}

static inline int nuwa_ufs_format_ufs2_line(char *buf, size_t cap,
                                            const struct nuwa_ufs_link_snap *lk,
                                            const uint64_t wb_report[12],
                                            uint32_t iacr_val) {
    if (!buf || cap == 0u || !lk) return 0;
    const unsigned vtxl = (lk->valid_mask & (1u << 0)) ? 1u : 0u;
    const unsigned vrxl = (lk->valid_mask & (1u << 1)) ? 1u : 0u;
    const unsigned vtxg = (lk->valid_mask & (1u << 2)) ? 1u : 0u;
    const unsigned vrxg = (lk->valid_mask & (1u << 3)) ? 1u : 0u;
    const unsigned vhs  = (lk->valid_mask & (1u << 4)) ? 1u : 0u;
    const unsigned vpm  = (lk->valid_mask & (1u << 5)) ? 1u : 0u;

    const unsigned wb_st = wb_report ? (unsigned)wb_report[0] : 0u;
    const unsigned wb_life = wb_report ? (unsigned)wb_report[4] : 0u;
    const unsigned wb_av = wb_report ? (unsigned)wb_report[5] : 0u;
    const unsigned wb_fb = wb_report ? (unsigned)wb_report[6] : 0u;
    const unsigned wb_fa = wb_report ? (unsigned)wb_report[7] : 0u;
    const unsigned wb_en = (wb_fa & 1u) ? 1u : 0u;
    const unsigned wb_cur = wb_report ? (unsigned)wb_report[10] : 0u;

    int n = snprintf(buf, cap,
                     "UFS2 link=pm:0x%x/tx:%cG%ux%u/rx:%cG%ux%u/hs:%s "
                     "wb=st:%u/en:%u/fl:0x%x->0x%x/life:%u/av:%u/cur:%u iacr=0x%08x",
                     vpm ? lk->pwr_mode : 0u,
                     nuwa_ufs_pwr_prefix(vpm, lk->pwr_mode, 0),
                     vtxg ? lk->tx_gear : 0u,
                     vtxl ? lk->tx_lanes : 0u,
                     nuwa_ufs_pwr_prefix(vpm, lk->pwr_mode, 1),
                     vrxg ? lk->rx_gear : 0u,
                     vrxl ? lk->rx_lanes : 0u,
                     nuwa_ufs_hs_series_str(vhs, lk->hs_series),
                     wb_st, wb_en, wb_fb, wb_fa, wb_life, wb_av, wb_cur, iacr_val);
    if (n < 0) {
        buf[0] = '\0';
        return 0;
    }
    if ((size_t)n >= cap) return (int)(cap - 1u);
    return n;
}

#endif /* NUWA_UFS_TELEMETRY_CORE_H */

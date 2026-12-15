// SPDX-License-Identifier: BSD-2-Clause-Patent
// nuwa (Xiaomi 13 Pro, SM8550) ST FingerTip/FTM5 touch controller board constants.
// Board/panel/DT values come from nuwa recovery FDT (/soc/qcom,qupv3_1_geni_se@ac0000/spi@a90000/fts@0)
// and docs/nuwa-touch-bringup-review-20261215.md; SM8550 SoC GCC/TLMM/SMMU/RSC register offsets
// follow UniXNU-sm8550-common / Linux sm8550 (gcc-sm8550.c / pinctrl-sm8550.c).
#ifndef NUWA_TOUCH_BOARD_H
#define NUWA_TOUCH_BOARD_H
#include <stdint.h>

// ---- QUPv3_1 SE4 & Apps SMMU (SM8550 + nuwa DT) ----
#define NTB_QUP_WRAPPER_BASE 0x00ac0000ULL
#define NTB_QUP_WRAPPER_SIZE 0x2000ULL
#define NTB_SE_BASE          0x00a90000ULL
#define NTB_SE_SIZE          0x4000ULL
#define NTB_QUP_SMMU_SID     0xa3u
#define NTB_APPS_SMMU_BASE   0x15000000ULL
#define NTB_APPS_SMMU_SIZE   0xd0000ULL
#define NTB_SE_GIC_SPI       357u

// ---- GCC (SM8550 clock-controller@100000, gcc_qupv3_wrap1_s4_clk = 0x65) ----
#define NTB_GCC_BASE         0x00100000ULL
#define NTB_GCC_VOTE_ENABLE  0x52008u
#define NTB_GCC_GPLL0_ENABLE 0x52018u
#define NTB_GCC_GPLL0_MODE   0x0u
#define NTB_VOTE_WRAP1_CORE_2X (1u << 18)
#define NTB_VOTE_WRAP1_CORE    (1u << 19)
#define NTB_VOTE_WRAP1_M_AHB   (1u << 20)
#define NTB_VOTE_WRAP1_S_AHB   (1u << 21)
#define NTB_VOTE_WRAP1_S4      (1u << 26)
#define NTB_VOTE_ALL (NTB_VOTE_WRAP1_CORE_2X | NTB_VOTE_WRAP1_CORE | \
                      NTB_VOTE_WRAP1_M_AHB | NTB_VOTE_WRAP1_S_AHB | NTB_VOTE_WRAP1_S4)
#define NTB_HALT_CORE_2X     0x23294u
#define NTB_HALT_CORE        0x23284u
#define NTB_HALT_M_AHB       0x2327cu
#define NTB_HALT_S_AHB       0x23280u
#define NTB_HALT_S4          0x184e4u
#define NTB_CBCR_CLK_OFF     (1u << 31)

// gcc_qupv3_wrap1_s4_clk_src: cmd_rcgr 0x184f0, DFS-managed
#define NTB_S4_RCG           0x184f0u
#define NTB_RCG_PERF_CFG(l)  (0x1cu + 4u * (l))
#define NTB_RCG_PERF_M(l)    (0x5cu + 4u * (l))
#define NTB_RCG_PERF_N(l)    (0x9cu + 4u * (l))
#define NTB_DFS_LEVELS       8u

// ---- TLMM (pinctrl@f100000, SM8550) ----
#define NTB_TLMM_BASE        0x0f100000ULL
#define NTB_GPIO_STRIDE      0x1000u
#define NTB_GPIO_RESET       24u
#define NTB_GPIO_IRQ         25u
#define NTB_GPIO_SPI_MISO    44u
#define NTB_GPIO_SPI_MOSI    45u
#define NTB_GPIO_SPI_CLK     46u
#define NTB_GPIO_SPI_CS      47u
#define NTB_FUNC_QUP1_SE4    1u
#define NTB_DRIVE_6MA        2u

// ---- RPMh / AOP cmd-db (SM8550) & nuwa touch rails ----
#define NTB_CMD_DB_BASE      0x81c60000ULL
#define NTB_CMD_DB_SIZE      0x20000ULL
#define NTB_RSC_DRV2_BASE    0x17a20000ULL
#define NTB_RSC_TCS_OFFSET   0x0d00u
#define NTB_RSC_TCS_STRIDE   672u
#define NTB_ACTIVE_TCS_COUNT 3u
#define NTB_VDD_RESOURCE     "ldob12"   // pm_humu_l12 (1.8 V)
#define NTB_VDD_MV           1800u
#define NTB_AVDD_RESOURCE    "ldom6"    // pm8010m_l6 (3.2 V)
#define NTB_AVDD_MV          3200u

// ---- SPI & ST FTM5 Panel (nuwa DT: 14400 x 32000, super-resolution=1, 12 MHz) ----
#define NTB_SPI_MODE         0u
#define NTB_SPI_HZ           12000000u
#define NTB_X_MAX            14400
#define NTB_Y_MAX            32000
#define NTB_SUPER_RES        1
#define NTB_HID_MAX          32767
#define NTB_CHIP_ID0         0x36u
#define NTB_CHIP_ID1         0x40u

static inline uint64_t ntb_src_hz(unsigned sel) {
    return sel == 0 ? 19200000ULL : sel == 1 ? 600000000ULL : sel == 6 ? 300000000ULL : 0ULL;
}

static inline uint64_t ntb_calc_rate(uint64_t prate, uint32_t m, uint32_t n, unsigned mode, unsigned hid) {
    if (hid) { prate *= 2ULL; prate /= hid + 1ULL; }
    if (mode && n) { prate *= m; prate /= n; }
    return prate;
}

static inline uint64_t ntb_dfs_level_hz(uint32_t cfg, uint32_t mreg, uint32_t nreg) {
    unsigned src = (cfg >> 8) & 7u, mode = (cfg >> 12) & 3u, hid = cfg & 0x1fu;
    uint32_t m = 0, n = 0;
    if (mode) { m = mreg & 0xffffu; n = ((~nreg) & 0xffffu) + m; }
    return ntb_calc_rate(ntb_src_hz(src), m, n, mode, hid);
}

struct ntb_clock_choice {
    unsigned level, div;
    uint64_t sclk_hz, actual_hz;
};

static inline int ntb_choose_clock(const uint64_t *level_hz, unsigned n, unsigned os,
                                   unsigned target, struct ntb_clock_choice *out) {
    int found = 0;
    for (unsigned l = 0; l < n; ++l) {
        uint64_t f = level_hz[l];
        if (!f) continue;
        uint64_t d = (f + (uint64_t)os * target - 1ULL) / ((uint64_t)os * target);
        if (d < 1ULL) d = 1ULL;
        if (d > 0xfffULL) continue;
        uint64_t actual = f / (os * d);
        if (actual > target) continue;
        if (!found || actual > out->actual_hz || (actual == out->actual_hz && d < out->div)) {
            out->level = l;
            out->div = (unsigned)d;
            out->sclk_hz = f;
            out->actual_hz = actual;
            found = 1;
        }
    }
    return found ? 0 : -1;
}
#endif

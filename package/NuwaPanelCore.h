// SPDX-License-Identifier: BSD-2-Clause-Patent
// Portable SM8550 DSI0 TPG FIFO encoder, INTF_1 Tear-Check offsets, and Xiaomi 13 Pro (nuwa)
// Samsung E6 (qcom,mdss_dsi_m2_38_0c_0a_dsc_cmd) 120Hz DCS refresh-switch command tables.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace nuwa_panel {

constexpr uint64_t kDsi0Base = 0x0ae94000ull;
constexpr uint32_t kDsi0Bytes = 0x1000u;

// SM8550 DSI 2.x controller registers (matches UniXNU-aston AstonPanel.cpp).
constexpr uint32_t kDsiHwVersion = 0x000u;
constexpr uint32_t kDsiCtrl = 0x004u;
constexpr uint32_t kDsiStatus = 0x008u;
constexpr uint32_t kDsiActiveV = 0x028u;
constexpr uint32_t kDsiDmaCtrl = 0x03cu;
constexpr uint32_t kDsiDmaLength = 0x04cu;
constexpr uint32_t kDsiTrigCtrl = 0x084u;
constexpr uint32_t kDsiSwTrigger = 0x090u;
constexpr uint32_t kDsiScheduleCtrl = 0x100u;
constexpr uint32_t kDsiScheduleCtrl2 = 0x104u;
constexpr uint32_t kDsiIntCtrl = 0x110u;
constexpr uint32_t kDsiTpgCtrl = 0x15cu;
constexpr uint32_t kDsiTpgInit = 0x17cu;
constexpr uint32_t kDsiTpgFifoReset = 0x1ecu;
constexpr uint32_t kDsiDmaSchedule = 0x390u;
constexpr uint32_t kDsiIntStatusBits = 0x55115501u;
constexpr uint32_t kDsiIntError = 1u << 24;
constexpr uint32_t kDsiIntDmaDone = 1u << 0;

constexpr uint32_t kDsiCtrlEnable = 1u << 0;
constexpr uint32_t kDsiCtrlVideo = 1u << 1;
constexpr uint32_t kDsiCtrlCommand = 1u << 2;

// Samsung E6 OLED (m2-38-0c-0a) DCS 0x51 is 12-bit linear DBV (0..0xfff, HBM above 0x7ff); cap normal slider at 0xbff (3071), matching pubglite55-UniXNU-nuwa.
constexpr uint32_t kPanelMaxLevel = 0xbffu;
constexpr uint32_t kPanelDefaultLevel = 0x5ffu;

// MDSS (0xae00000) -> MDP (0xae01000) -> INTF_1 (DSI0) = 0xae36000.
constexpr uint64_t kIntf1Base = 0x0ae36000ull;
constexpr uint32_t kIntf1Bytes = 0x1000u;

// Verified from upstream Linux drivers/clk/qcom/dispcc-sm8550.c (SM8550 DISP_CC @ 0x0af00000).
constexpr uint64_t kDispCcBase = 0x0af00000ull;
constexpr uint32_t kDispCcBytes = 0x10000u;
constexpr uint32_t kDispCcPll0 = 0x0000u;
constexpr uint32_t kDispCcPll1 = 0x1000u;
constexpr uint32_t kPllMode = 0x00u;
constexpr uint32_t kPllOpmode = 0x04u;
constexpr uint32_t kPllLVal = 0x10u;
constexpr uint32_t kPllAlphaVal = 0x14u;
constexpr uint32_t kDispCcMdpCbcr = 0x800cu;
constexpr uint32_t kDispCcMdpLutCbcr = 0x8018u;
constexpr uint32_t kDispCcMdpCmdRcgr = 0x80d8u;
constexpr uint32_t kDispCcMdpCfgRcgr = 0x80dcu;
constexpr uint32_t kDispCcMdp1Cbcr = 0xa004u;
constexpr uint32_t kDispCcPclk0CmdRcgr = 0x80a8u;
constexpr uint32_t kDispCcPclk0CfgRcgr = 0x80acu;
constexpr uint32_t kDispCcByte0CmdRcgr = 0x8108u;
constexpr uint32_t kDispCcByte0CfgRcgr = 0x810cu;
constexpr uint32_t kDispCcByte0DivReg = 0x8120u;

constexpr uint64_t kDsi0PhyBase = 0x0ae95000ull;
constexpr uint32_t kDsi0PhyBytes = 0x1000u;
constexpr uint32_t kDsiPhyClkCfg0 = 0x010u;
constexpr uint32_t kDsiPhyClkCfg1 = 0x014u;
constexpr uint32_t kDsiPllOff = 0x500u;
constexpr uint32_t kDsiPllDecDiv = 0x0e0u;
constexpr uint32_t kDsiPllFracLo = 0x0e4u;
constexpr uint32_t kDsiPllFracMid = 0x0e8u;
constexpr uint32_t kDsiPllFracHi = 0x0ecu;
constexpr uint32_t kDsiPllOutdiv = 0x154u;

constexpr uint64_t kMdpVigBase = 0x0ae05000ull; // MDP (0x0ae01000) + VIG0 (0x4000)
constexpr uint32_t kMdpVigBytes = 0x4000u;       // covers VIG0 (+0x0000) and VIG1 (+0x2000)
constexpr uint32_t kVigDangerLut = 0x060u;
constexpr uint32_t kVigSafeLut = 0x064u;
constexpr uint32_t kVigQosCtrl = 0x06cu;
constexpr uint32_t kVigCreqLut0 = 0x074u;
constexpr uint32_t kVigCreqLut1 = 0x078u;
constexpr uint32_t kVigCdpCntl = 0x134u;

// Linux drivers/gpu/drm/msm/disp/dpu1/dpu_hw_intf.c INTF_TEAR_* offsets.
constexpr uint32_t kTearVsyncSel = 0x280u;
constexpr uint32_t kTearCheckEn = 0x284u;
constexpr uint32_t kTearSyncCfgVsync = 0x288u;
constexpr uint32_t kTearSyncCfgHeight = 0x28cu;
constexpr uint32_t kTearWrCount = 0x290u;
constexpr uint32_t kTearVsyncInitVal = 0x294u;
constexpr uint32_t kTearIntCountVal = 0x298u;
constexpr uint32_t kTearSyncThresh = 0x29cu;
constexpr uint32_t kTearStartPos = 0x2a0u;
constexpr uint32_t kTearRdPtrIrq = 0x2a4u;
constexpr uint32_t kTearWrPtrIrq = 0x2a8u;
constexpr uint32_t kTearOutLineCount = 0x2acu;
constexpr uint32_t kTearLineCount = 0x2b0u;
constexpr uint32_t kTearAutorefresh = 0x2b4u;

constexpr uint32_t kVsyncCountMask = 0x7ffffu;

inline uint32_t halveVsyncCount(uint32_t reg) {
    const uint32_t count = reg & kVsyncCountMask;
    if (count <= 1u) return reg;
    return (reg & ~kVsyncCountMask) | ((count / 2u) & kVsyncCountMask);
}

struct DcsCmd {
    uint8_t dt;
    uint8_t len;
    uint8_t data[16];
};

// Encodes one MIPI DCS packet into 32-bit TPG FIFO words (returns word count, 0 on error).
inline unsigned packDcsWords(const DcsCmd &cmd, uint32_t *outWords, unsigned maxWords) {
    if (!outWords || maxWords == 0 || cmd.len == 0 || cmd.len > sizeof(cmd.data)) return 0;
    if (cmd.dt == 0x05u) {
        if (cmd.len != 1u) return 0;
        outWords[0] = 0x80000000u | (0x05u << 16) | uint32_t(cmd.data[0]);
        return 1u;
    }
    if (cmd.dt == 0x15u) {
        if (cmd.len != 2u) return 0;
        outWords[0] = 0x80000000u | (0x15u << 16) | (uint32_t(cmd.data[1]) << 8) | uint32_t(cmd.data[0]);
        return 1u;
    }
    if (cmd.dt == 0x39u) {
        const unsigned payloadWords = (unsigned(cmd.len) + 3u) / 4u;
        const unsigned total = 1u + payloadWords;
        if (total > maxWords) return 0;
        outWords[0] = 0xc0000000u | (0x39u << 16) | uint32_t(cmd.len);
        for (unsigned w = 0; w < payloadWords; ++w) {
            const unsigned base = w * 4u;
            uint32_t word = 0;
            for (unsigned b = 0; b < 4u && base + b < cmd.len; ++b) {
                word |= uint32_t(cmd.data[base + b]) << (8u * b);
            }
            outWords[1u + w] = word;
        }
        return total;
    }
    return 0;
}

// Enable backlight dimming block control (WRCTRLD 0x53 = 0x20, BCTRL=1) per panel-m2-38-0c-0a.dtsi.
inline constexpr DcsCmd kWrctrldOn = {0x15, 2, {0x53, 0x20}};

// LineageOS dsi_panel.c:589-592 (M2_PANEL_PA): skip forbidden DBV band [326..331] around the 328 (80-nit) EM-cycle boundary.
inline constexpr uint32_t sanitizePanelDbv(uint32_t level) {
    if (level > kPanelMaxLevel) level = kPanelMaxLevel;
    if (level >= 329u && level <= 331u) return 332u;
    if (level >= 326u && level <= 328u) return 325u;
    return level;
}

// Build Samsung E6 MIPI DCS Write Display Brightness (0x51, big-endian 12-bit DBV 0..0x7ff).
inline DcsCmd makeBrightnessCmd(uint32_t level) {
    const uint32_t clamped = sanitizePanelDbv(level);
    return {0x39, 3, {0x51, uint8_t((clamped >> 8) & 0xffu), uint8_t(clamped & 0xffu)}};
}

// LineageOS dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi:600-632 EM-cycle 1920Hz PWM switch (manual 120Hz mode).
// Crossing <= 325 enables 16-pulse gamma (BD 21 8F, 65 04); crossing >= 332 restores 3-pulse (BD 21 82, 65 01).
inline void buildEm16PulseCmds(bool enable16Pulse, uint32_t dbv, DcsCmd out[12]) {
    const uint8_t bdMode = enable16Pulse ? 0x8Fu : 0x82u;
    const uint8_t emSel = enable16Pulse ? 0x04u : 0x01u;
    const uint32_t clamped = sanitizePanelDbv(dbv);
    out[0] = {0x39, 3, {0xF0, 0x5A, 0x5A}};
    out[1] = {0x39, 3, {0xBD, 0x21, bdMode}};
    out[2] = {0x39, 4, {0xB0, 0x00, 0x21, 0xBD}};
    if (enable16Pulse) {
        out[3] = {0x39, 15, {0xBD, 0x10, 0x00, 0x20, 0x00, 0x30, 0x00, 0x40, 0x00, 0x05, 0x00, 0x70, 0x00, 0xB0, 0x00}};
    } else {
        out[3] = {0x39, 15, {0xBD, 0x03, 0x00, 0x06, 0x00, 0x09, 0x00, 0x0C, 0x00, 0x01, 0x00, 0x15, 0x00, 0x21, 0x00}};
    }
    out[4] = {0x39, 4, {0xB0, 0x00, 0x0C, 0x63}};
    out[5] = {0x39, 2, {0x63, 0x20}};
    out[6] = {0x39, 4, {0xB0, 0x03, 0x37, 0x65}};
    out[7] = {0x15, 2, {0x65, emSel}};
    out[8] = {0x39, 3, {0xBD, 0x21, bdMode}};
    out[9] = {0x39, 3, {0x51, uint8_t((clamped >> 8) & 0xffu), uint8_t(clamped & 0xffu)}};
    out[10] = {0x15, 2, {0xF7, 0x0F}};
    out[11] = {0x39, 3, {0xF0, 0xA5, 0xA5}};
}

// Full-panel column/page window (CASET 0..1439, PASET 0..3199) for 1440x3200 Samsung E6.
inline constexpr DcsCmd kWindowFull[] = {
    {0x39, 5, {0x2A, 0x00, 0x00, 0x05, 0x9F}},
    {0x39, 5, {0x2B, 0x00, 0x00, 0x0C, 0x7F}},
};

// LineageOS dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi timing@wqhd_120hz_index_01 FIX TE ON.
inline constexpr DcsCmd kFixTe120[] = {
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x15, 2, {0xB9, 0x41}},
    {0x39, 4, {0xB0, 0x00, 0x06, 0xB9}},
    {0x39, 7, {0xB9, 0x0C, 0x9E, 0x0C, 0x9E, 0x00, 0x1D}},
    {0x39, 2, {0xF7, 0x0F}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
};

// Manual mode locked to 120Hz (dtsi manual-mode sequence with 60 00 = 120Hz).
inline constexpr DcsCmd kManual120[] = {
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x39, 4, {0xB0, 0x00, 0x08, 0xCB}},
    {0x39, 2, {0xCB, 0x12}},
    {0x39, 3, {0xBD, 0x21, 0x82}},
    {0x39, 4, {0xB0, 0x00, 0x10, 0xBD}},
    {0x39, 2, {0xBD, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x21, 0xBD}},
    {0x39, 15, {0xBD, 0x03, 0x00, 0x06, 0x00, 0x09, 0x00, 0x0C, 0x00, 0x01, 0x00, 0x15, 0x00, 0x21, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x61, 0xBD}},
    {0x39, 10, {0xBD, 0x04, 0x00, 0x08, 0x00, 0x0C, 0x00, 0x10, 0x00, 0x74}},
    {0x39, 4, {0xB0, 0x00, 0x12, 0xBD}},
    {0x39, 2, {0xBD, 0x01}},
    {0x39, 4, {0xB0, 0x00, 0x16, 0xBD}},
    {0x39, 3, {0xBD, 0x00, 0x00}},
    {0x39, 2, {0xBD, 0x21}},
    {0x39, 2, {0x60, 0x00}},
    {0x39, 2, {0xF7, 0x0F}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
};

// Auto 120-60Hz timing switch sequence from dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi timing@wqhd_120hz_index_01.
inline constexpr DcsCmd kAuto120[] = {
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x39, 4, {0xB0, 0x00, 0x08, 0xCB}},
    {0x39, 2, {0xCB, 0x12}},
    {0x39, 3, {0xBD, 0x21, 0x02}},
    {0x39, 4, {0xB0, 0x00, 0x10, 0xBD}},
    {0x39, 2, {0xBD, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x21, 0xBD}},
    {0x39, 15, {0xBD, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, 0x00, 0x05, 0x00, 0x07, 0x00, 0x0B, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x61, 0xBD}},
    {0x39, 10, {0xBD, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, 0x00, 0x1D}},
    {0x39, 4, {0xB0, 0x00, 0x12, 0xBD}},
    {0x39, 2, {0xBD, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x17, 0xBD}},
    {0x39, 2, {0xBD, 0x00}},
    {0x39, 2, {0xBD, 0x23}},
    {0x39, 4, {0xB0, 0x00, 0x14, 0xBD}},
    {0x39, 2, {0xBD, 0x01}},
    {0x39, 4, {0xB0, 0x00, 0x16, 0xBD}},
    {0x39, 3, {0xBD, 0x00, 0x00}},
    {0x39, 2, {0xF7, 0x0F}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
};

// Manual 60Hz timing switch sequence from dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi timing@wqhd_60hz_index_00
// (FIX TE OFF + Manual mode, 0x60 0x01 = 60Hz). Used by nuwa-panel-hz=122 below the 80-nit DBV threshold.
inline constexpr DcsCmd kManual60[] = {
    {0x39, 5, {0x2A, 0x00, 0x00, 0x05, 0x9F}},
    {0x39, 5, {0x2B, 0x00, 0x00, 0x0C, 0x7F}},
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x39, 2, {0xC3, 0x0C}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x15, 2, {0xB9, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x06, 0xB9}},
    {0x39, 7, {0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {0x39, 2, {0xF7, 0x0F}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
    {0x39, 3, {0xF0, 0x5A, 0x5A}},
    {0x39, 4, {0xB0, 0x00, 0x08, 0xCB}},
    {0x39, 2, {0xCB, 0x12}},
    {0x39, 3, {0xBD, 0x21, 0x82}},
    {0x39, 4, {0xB0, 0x00, 0x10, 0xBD}},
    {0x39, 2, {0xBD, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x21, 0xBD}},
    {0x39, 15, {0xBD, 0x03, 0x00, 0x06, 0x00, 0x09, 0x00, 0x0C, 0x00, 0x01, 0x00, 0x15, 0x00, 0x21, 0x00}},
    {0x39, 4, {0xB0, 0x00, 0x61, 0xBD}},
    {0x39, 10, {0xBD, 0x04, 0x00, 0x08, 0x00, 0x0C, 0x00, 0x10, 0x00, 0x74}},
    {0x39, 4, {0xB0, 0x00, 0x12, 0xBD}},
    {0x39, 2, {0xBD, 0x01}},
    {0x39, 4, {0xB0, 0x00, 0x16, 0xBD}},
    {0x39, 3, {0xBD, 0x00, 0x00}},
    {0x39, 2, {0xBD, 0x21}},
    {0x39, 2, {0x60, 0x01}},
    {0x39, 2, {0xF7, 0x0F}},
    {0x39, 3, {0xF0, 0xA5, 0xA5}},
};

// nuwa-sm8550-sde-display-mtp.dtsi mi,panel-1920pwm-dbv-threshold = <328> (80 nit):
// below this DBV the panel uses the 16-pulse gamma / 1920 Hz PWM path.
// mode=122 applies hysteresis around 328 and a switch cooldown so slider drags never thrash DCS mode.
constexpr uint32_t kPeakRefreshDbvThreshold = 328u;
constexpr uint32_t kPeakRefreshDbvLow = 260u;
constexpr uint32_t kPeakRefreshDbvHigh = 380u;
constexpr uint32_t kRefreshSwitchCooldownMs = 250u;

inline constexpr bool wantsPeakRefresh(uint32_t level) {
    return level > kPeakRefreshDbvThreshold;
}

inline constexpr bool wantsPeakRefreshHyst(uint32_t level, bool currentlyHigh) {
    return currentlyHigh ? (level > kPeakRefreshDbvLow) : (level >= kPeakRefreshDbvHigh);
}

}  // namespace nuwa_panel

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure C++ core for nuwa (Xiaomi 13 Pro, Samsung E6 LTPO OLED m2_38_0c_0a_dsc_cmd)
// dynamic 120Hz/60Hz DCS sequencing, INTF_1_TE VSYNC_COUNT halving, and
// DBV-gated Auto 120-60Hz / wake-restore state machine.
//
// Provenance: DCS tables, INTF_1_TE register offsets, packDcsWords(), and
// halveVsyncCount() ported verbatim from pubglite55/UniXNU-nuwa
// package/NuwaPanelCore.h (BSD-2-Clause-Patent), derived from LineageOS
// dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi & nuwa-sm8550-sde-display-mtp.dtsi.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace nuwa_panel {

constexpr uint64_t kDsi0Base = 0x0ae94000ULL;
constexpr uint64_t kDsi0Size = 0x1000ULL;

// DPU 9.0 INTF_1_TEAR tear-check block (MDP 0x0ae01000 + INTF_1_TE_OFF 0x35000 = 0x0ae36000)
constexpr uint64_t kIntf1TeBase = 0x0ae36000ULL;
constexpr uint64_t kIntf1TeSize = 0x1000ULL;
constexpr uint32_t kTearSyncCfgVsync  = 0x288u;  // INTF_TEAR_SYNC_CONFIG_VSYNC
constexpr uint32_t kTearIntCountVal   = 0x298u;  // INTF_TEAR_INT_COUNT_VAL
constexpr uint32_t kTearLineCount     = 0x2b0u;  // INTF_TEAR_LINE_COUNT
constexpr uint32_t kTearLineCountMask = 0x3fffu;
constexpr uint32_t kVsyncCountMask    = 0x7ffffu;

constexpr uint32_t kMaxLevel = 2047u;  // mi,mdss-dsi-fac-bl-max-level = 0x7ff

// nuwa-sm8550-sde-display-mtp.dtsi mi,panel-1920pwm-dbv-threshold = <328> (80 nit):
// below this DBV the panel uses 16-pulse gamma / 1920 Hz PWM, so peak refresh is
// gated down to 60Hz to avoid low-brightness LTPO green tint / flicker.
constexpr uint32_t kPeakRefreshDbvThreshold = 328u;

inline constexpr bool wantsPeakRefresh(uint32_t level) {
	return level > kPeakRefreshDbvThreshold;
}

struct DcsCmd {
	uint8_t dt;        // 0x05 (DCS short 0-param), 0x15 (DCS short 1-param), 0x39 (DCS long)
	uint8_t len;       // payload byte count (1..16)
	uint8_t data[16];  // payload bytes
};

// Pack a DcsCmd into SM8550 DSI0 TPG command-DMA FIFO 32-bit words.
// Returns word count (1..5), or 0 on invalid input.
inline size_t packDcsWords(const DcsCmd &cmd, uint32_t out[5]) {
	if (cmd.len == 0u || cmd.len > 16u) return 0u;
	if (cmd.dt == 0x05u) {
		if (cmd.len != 1u) return 0u;
		out[0] = (0x80u << 24) | (0x05u << 16) | static_cast<uint32_t>(cmd.data[0]);
		return 1u;
	}
	if (cmd.dt == 0x15u) {
		if (cmd.len != 2u) return 0u;
		out[0] = (0x80u << 24) | (0x15u << 16) |
		         (static_cast<uint32_t>(cmd.data[1]) << 8) |
		         static_cast<uint32_t>(cmd.data[0]);
		return 1u;
	}
	if (cmd.dt == 0x39u) {
		out[0] = (0xc0u << 24) | (0x39u << 16) | static_cast<uint32_t>(cmd.len);
		const size_t nPayloadWords = (static_cast<size_t>(cmd.len) + 3u) / 4u;
		for (size_t w = 0; w < nPayloadWords; ++w) {
			uint32_t word = 0u;
			for (size_t b = 0; b < 4u; ++b) {
				const size_t idx = w * 4u + b;
				if (idx < cmd.len) {
					word |= static_cast<uint32_t>(cmd.data[idx]) << (b * 8u);
				}
			}
			out[1u + w] = word;
		}
		return 1u + nPayloadWords;
	}
	return 0u;
}

// DCS 0x51 (set_display_brightness), 12-bit big-endian (inverted DBV), clamped to kMaxLevel.
inline DcsCmd makeBrightnessCmd(uint32_t level) {
	if (level > kMaxLevel) level = kMaxLevel;
	DcsCmd c = {0x39u, 3u, {}};
	c.data[0] = 0x51u;
	c.data[1] = static_cast<uint8_t>((level >> 8) & 0xffu);
	c.data[2] = static_cast<uint8_t>(level & 0xffu);
	return c;
}

// Halve the low 19-bit VSYNC_COUNT field in INTF_TEAR_SYNC_CONFIG_VSYNC while
// preserving upper control bits (bits 31..19). Used when moving from 60Hz -> 120Hz
// so DPU tear-check scan-line pacing matches the 8.33 ms hardware TE period.
inline uint32_t halveVsyncCount(uint32_t reg) {
	const uint32_t count = reg & kVsyncCountMask;
	const uint32_t halved = count >> 1;
	return (reg & ~kVsyncCountMask) | (halved & kVsyncCountMask);
}

// Full-panel column/page window (CASET 0..1439, PASET 0..3199) for 1440x3200 Samsung E6.
inline constexpr DcsCmd kWindowFull[2] = {
	{0x39u, 5u, {0x2au, 0x00u, 0x00u, 0x05u, 0x9fu}},
	{0x39u, 5u, {0x2bu, 0x00u, 0x00u, 0x0cu, 0x7fu}},
};

// LineageOS dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi timing@wqhd_120hz_index_01 FIX TE ON (6 packets).
inline constexpr DcsCmd kFixTe120[6] = {
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x15u, 2u, {0xb9u, 0x41u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x06u, 0xb9u}},
	{0x39u, 7u, {0xb9u, 0x0cu, 0x9eu, 0x0cu, 0x9eu, 0x00u, 0x1du}},
	{0x39u, 2u, {0xf7u, 0x0fu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
};

// Manual mode locked to 120Hz (dtsi manual-mode sequence with 60 00 = 120Hz, 18 packets).
inline constexpr DcsCmd kManual120[18] = {
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x08u, 0xcbu}},
	{0x39u, 2u, {0xcbu, 0x12u}},
	{0x39u, 3u, {0xbdu, 0x21u, 0x82u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x10u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x21u, 0xbdu}},
	{0x39u, 15u, {0xbdu, 0x03u, 0x00u, 0x06u, 0x00u, 0x09u, 0x00u, 0x0cu,
	              0x00u, 0x01u, 0x00u, 0x15u, 0x00u, 0x21u, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x61u, 0xbdu}},
	{0x39u, 10u, {0xbdu, 0x04u, 0x00u, 0x08u, 0x00u, 0x0cu, 0x00u, 0x10u, 0x00u, 0x74u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x12u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x01u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x16u, 0xbdu}},
	{0x39u, 3u, {0xbdu, 0x00u, 0x00u}},
	{0x39u, 2u, {0xbdu, 0x21u}},
	{0x39u, 2u, {0x60u, 0x00u}},
	{0x39u, 2u, {0xf7u, 0x0fu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
};

// Auto 120-60Hz timing switch sequence from dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi
// timing@wqhd_120hz_index_01 (21 packets).
inline constexpr DcsCmd kAuto120[21] = {
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x08u, 0xcbu}},
	{0x39u, 2u, {0xcbu, 0x12u}},
	{0x39u, 3u, {0xbdu, 0x21u, 0x02u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x10u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x21u, 0xbdu}},
	{0x39u, 15u, {0xbdu, 0x01u, 0x00u, 0x02u, 0x00u, 0x03u, 0x00u, 0x04u,
	              0x00u, 0x05u, 0x00u, 0x07u, 0x00u, 0x0bu, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x61u, 0xbdu}},
	{0x39u, 10u, {0xbdu, 0x01u, 0x00u, 0x02u, 0x00u, 0x03u, 0x00u, 0x04u, 0x00u, 0x1du}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x12u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x17u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x00u}},
	{0x39u, 2u, {0xbdu, 0x23u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x14u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x01u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x16u, 0xbdu}},
	{0x39u, 3u, {0xbdu, 0x00u, 0x00u}},
	{0x39u, 2u, {0xf7u, 0x0fu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
};

// Manual 60Hz timing switch sequence from dsi-panel-m2-38-0c-0a-dsc-cmd.dtsi
// timing@wqhd_60hz_index_00 (FIX TE OFF + Manual mode, 0x60 0x01 = 60Hz, 29 packets).
inline constexpr DcsCmd kManual60[29] = {
	{0x39u, 5u, {0x2au, 0x00u, 0x00u, 0x05u, 0x9fu}},
	{0x39u, 5u, {0x2bu, 0x00u, 0x00u, 0x0cu, 0x7fu}},
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x39u, 2u, {0xc3u, 0x0cu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x15u, 2u, {0xb9u, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x06u, 0xb9u}},
	{0x39u, 7u, {0xb9u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u}},
	{0x39u, 2u, {0xf7u, 0x0fu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
	{0x39u, 3u, {0xf0u, 0x5au, 0x5au}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x08u, 0xcbu}},
	{0x39u, 2u, {0xcbu, 0x12u}},
	{0x39u, 3u, {0xbdu, 0x21u, 0x82u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x10u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x21u, 0xbdu}},
	{0x39u, 15u, {0xbdu, 0x03u, 0x00u, 0x06u, 0x00u, 0x09u, 0x00u, 0x0cu,
	              0x00u, 0x01u, 0x00u, 0x15u, 0x00u, 0x21u, 0x00u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x61u, 0xbdu}},
	{0x39u, 10u, {0xbdu, 0x04u, 0x00u, 0x08u, 0x00u, 0x0cu, 0x00u, 0x10u, 0x00u, 0x74u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x12u, 0xbdu}},
	{0x39u, 2u, {0xbdu, 0x01u}},
	{0x39u, 4u, {0xb0u, 0x00u, 0x16u, 0xbdu}},
	{0x39u, 3u, {0xbdu, 0x00u, 0x00u}},
	{0x39u, 2u, {0xbdu, 0x21u}},
	{0x39u, 2u, {0x60u, 0x01u}},
	{0x39u, 2u, {0xf7u, 0x0fu}},
	{0x39u, 3u, {0xf0u, 0xa5u, 0xa5u}},
};

enum class RefreshAction : uint8_t {
	kNone = 0,
	kEnter120Auto = 1,
	kEnter120Manual = 2,
	kEnter60Manual = 3,
};

struct RefreshDecision {
	RefreshAction action = RefreshAction::kNone;
	bool sendFixTe = false;
	bool halveVsync = false;
	uint32_t targetPeakHz = 60u;
};

struct PanelRefreshState {
	uint32_t mode = 121u;          // 60, 120 (manual), 121 (all-DBV auto, default), 122 (DBV>328 auto)
	uint32_t activePeakHz = 60u;   // 60 or 120
	bool fixTeApplied = false;     // true when panel FIX TE 120Hz is active
	bool vsyncHalved = false;      // true when INTF_1_TE VSYNC_COUNT is halved
	bool initialized = false;      // false until first switch or after OLED sleep

	static uint32_t sanitizeMode(uint32_t raw) {
		if (raw == 60u || raw == 120u || raw == 121u || raw == 122u) return raw;
		return 121u;
	}

	bool wantsHigh(uint32_t dbv) const {
		if (mode == 60u) return false;
		if (mode == 120u || mode == 121u) return true;
		return wantsPeakRefresh(dbv);
	}

	RefreshDecision evaluate(uint32_t dbv, bool forceReapply = false) const {
		RefreshDecision d;
		if (mode == 60u) {
			d.targetPeakHz = 60u;
			if (forceReapply || !initialized || activePeakHz != 60u || vsyncHalved) {
				d.action = RefreshAction::kEnter60Manual;
				d.sendFixTe = false;
				d.halveVsync = false;
			}
			return d;
		}
		const bool high = wantsHigh(dbv);
		d.targetPeakHz = high ? 120u : 60u;
		if (!forceReapply && initialized && activePeakHz == d.targetPeakHz && vsyncHalved == high) {
			return d;
		}
		if (high) {
			d.action = (mode == 120u) ? RefreshAction::kEnter120Manual : RefreshAction::kEnter120Auto;
			d.sendFixTe = forceReapply || !fixTeApplied;
			d.halveVsync = true;
		} else {
			d.action = RefreshAction::kEnter60Manual;
			d.sendFixTe = false;
			d.halveVsync = false;
		}
		return d;
	}

	void commit(const RefreshDecision &d) {
		if (d.action == RefreshAction::kNone) return;
		initialized = true;
		activePeakHz = d.targetPeakHz;
		vsyncHalved = d.halveVsync;
		fixTeApplied = (d.action != RefreshAction::kEnter60Manual);
	}

	void onSleep() {
		initialized = false;
		fixTeApplied = false;
		activePeakHz = 60u;
		vsyncHalved = false;
	}
};

}  // namespace nuwa_panel

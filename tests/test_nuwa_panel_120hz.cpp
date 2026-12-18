// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit tests for NuwaPanelCore.h (Samsung E6 LTPO 120Hz/60Hz DCS packing,
// INTF_1_TE VSYNC_COUNT halving, DBV=328 gating, and OLED sleep/wake restore).
#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include "../package/power/NuwaPanelCore.h"

using namespace nuwa_panel;

static void testHalveVsyncCount() {
	// Upper bits (31..19) preserved, low 19-bit VSYNC_COUNT halved.
	const uint32_t sample = 0x80180000u | 0x13880u;  // 80000 -> 40000 (0x9c40)
	const uint32_t halved = halveVsyncCount(sample);
	assert((halved & ~kVsyncCountMask) == (sample & ~kVsyncCountMask));
	assert((halved & kVsyncCountMask) == 0x9c40u);

	// Odd count rounds down cleanly, upper bits untouched.
	const uint32_t odd = 0xfff80000u | 0x7ffffu;
	assert(halveVsyncCount(odd) == (0xfff80000u | 0x3ffffu));

	// Zero count stays zero.
	assert(halveVsyncCount(0x80000000u) == 0x80000000u);
	printf("PASS testHalveVsyncCount\n");
}

static void testPackDcsWords() {
	uint32_t w[5] = {};

	// DCS short 0-param (0x05)
	DcsCmd c05 = {0x05u, 1u, {0x28u}};
	assert(packDcsWords(c05, w) == 1u);
	assert(w[0] == 0x80050028u);

	// DCS short 1-param (0x15)
	DcsCmd c15 = {0x15u, 2u, {0xb9u, 0x41u}};
	assert(packDcsWords(c15, w) == 1u);
	assert(w[0] == 0x801541b9u);

	// DCS long 3-byte (0x39)
	DcsCmd c39 = {0x39u, 3u, {0xf0u, 0x5au, 0x5au}};
	assert(packDcsWords(c39, w) == 2u);
	assert(w[0] == 0xc0390003u);
	assert(w[1] == 0x005a5af0u);

	// DCS long 15-byte (5 words total)
	assert(packDcsWords(kAuto120[7], w) == 5u);
	assert(w[0] == 0xc039000fu);
	assert((w[1] & 0xffu) == 0xbdu);

	// Invalid inputs rejected
	DcsCmd badLen = {0x39u, 0u, {}};
	assert(packDcsWords(badLen, w) == 0u);
	DcsCmd badShort = {0x05u, 2u, {0x28u, 0x00u}};
	assert(packDcsWords(badShort, w) == 0u);
	DcsCmd badDt = {0x29u, 2u, {0x01u, 0x02u}};
	assert(packDcsWords(badDt, w) == 0u);

	// Validate all Samsung E6 tables pack cleanly
	static_assert(sizeof(kWindowFull) / sizeof(kWindowFull[0]) == 2u, "kWindowFull count");
	static_assert(sizeof(kFixTe120) / sizeof(kFixTe120[0]) == 6u, "kFixTe120 count");
	static_assert(sizeof(kManual120) / sizeof(kManual120[0]) == 18u, "kManual120 count");
	static_assert(sizeof(kAuto120) / sizeof(kAuto120[0]) == 21u, "kAuto120 count");
	static_assert(sizeof(kManual60) / sizeof(kManual60[0]) == 29u, "kManual60 count");
	for (const auto &cmd : kWindowFull) assert(packDcsWords(cmd, w) == 3u);
	for (const auto &cmd : kFixTe120)   assert(packDcsWords(cmd, w) >= 1u);
	for (const auto &cmd : kManual120) assert(packDcsWords(cmd, w) >= 1u);
	for (const auto &cmd : kAuto120)   assert(packDcsWords(cmd, w) >= 1u);
	for (const auto &cmd : kManual60)  assert(packDcsWords(cmd, w) >= 1u);
	printf("PASS testPackDcsWords\n");
}

static void testBrightnessCmd() {
	DcsCmd c0 = makeBrightnessCmd(0u);
	assert(c0.dt == 0x39u && c0.len == 3u && c0.data[0] == 0x51u && c0.data[1] == 0x00u && c0.data[2] == 0x00u);

	DcsCmd c650 = makeBrightnessCmd(650u);  // 0x028a
	assert(c650.data[0] == 0x51u && c650.data[1] == 0x02u && c650.data[2] == 0x8au);

	DcsCmd cClamp = makeBrightnessCmd(9999u);  // clamps to 2047 = 0x07ff
	assert(cClamp.data[1] == 0x07u && cClamp.data[2] == 0xffu);
	printf("PASS testBrightnessCmd\n");
}

static void testDbvGatingAndModes() {
	assert(PanelRefreshState::sanitizeMode(60u) == 60u);
	assert(PanelRefreshState::sanitizeMode(120u) == 120u);
	assert(PanelRefreshState::sanitizeMode(121u) == 121u);
	assert(PanelRefreshState::sanitizeMode(122u) == 122u);
	assert(PanelRefreshState::sanitizeMode(0u) == 121u);
	assert(PanelRefreshState::sanitizeMode(90u) == 121u);

	// Mode 122: brightness-gated Auto 120-60Hz at DBV > 328
	PanelRefreshState st = {};
	st.mode = 122u;
	st.initialized = true;
	st.activePeakHz = 60u;
	st.vsyncHalved = false;

	// Pre-UI boot dim (320 <= 328) and exact threshold (328 <= 328) stay 60Hz (no-op)
	assert(st.evaluate(320u).action == RefreshAction::kNone);
	assert(st.evaluate(328u).action == RefreshAction::kNone);

	// Crossing above 328 -> Auto 120-60Hz + FIX TE + halve VSYNC_COUNT
	RefreshDecision d1 = st.evaluate(329u);
	assert(d1.action == RefreshAction::kEnter120Auto);
	assert(d1.sendFixTe == true);
	assert(d1.halveVsync == true);
	assert(d1.targetPeakHz == 120u);
	st.commit(d1);
	assert(st.activePeakHz == 120u && st.fixTeApplied && st.vsyncHalved);

	// Further brightness changes above 328 are no-ops
	assert(st.evaluate(650u).action == RefreshAction::kNone);
	assert(st.evaluate(2047u).action == RefreshAction::kNone);

	// Dropping to <= 328 -> Manual 60Hz + restore VSYNC_COUNT
	RefreshDecision d2 = st.evaluate(328u);
	assert(d2.action == RefreshAction::kEnter60Manual);
	assert(d2.sendFixTe == false);
	assert(d2.halveVsync == false);
	assert(d2.targetPeakHz == 60u);
	st.commit(d2);
	assert(st.activePeakHz == 60u && !st.fixTeApplied && !st.vsyncHalved);

	// Rising back above 328 MUST re-send kFixTe120 because kManual60 turned FIX TE OFF
	RefreshDecision d3 = st.evaluate(350u);
	assert(d3.action == RefreshAction::kEnter120Auto);
	assert(d3.sendFixTe == true);
	assert(d3.halveVsync == true);
	st.commit(d3);

	// Mode 121: all-DBV Auto 120-60Hz
	PanelRefreshState st121 = {};
	st121.mode = 121u;
	RefreshDecision d121 = st121.evaluate(200u);
	assert(d121.action == RefreshAction::kEnter120Auto && d121.sendFixTe && d121.halveVsync);

	// Mode 120: locked Manual 120Hz
	PanelRefreshState st120 = {};
	st120.mode = 120u;
	RefreshDecision d120 = st120.evaluate(200u);
	assert(d120.action == RefreshAction::kEnter120Manual && d120.sendFixTe && d120.halveVsync);

	// Mode 60: rollback to 60Hz even at max DBV
	PanelRefreshState st60 = {};
	st60.mode = 60u;
	RefreshDecision d60 = st60.evaluate(2047u);
	assert(d60.action == RefreshAction::kEnter60Manual && !d60.sendFixTe && !d60.halveVsync);
	printf("PASS testDbvGatingAndModes\n");
}

static void testSleepWakeRestore() {
	PanelRefreshState st = {};
	st.mode = 122u;
	st.commit(st.evaluate(650u, true));
	assert(st.activePeakHz == 120u && st.fixTeApplied && st.vsyncHalved);

	// OLED sleep resets panel registers back to 60Hz default
	st.onSleep();
	assert(!st.initialized && !st.fixTeApplied && !st.vsyncHalved && st.activePeakHz == 60u);

	// Wake at DBV=350 (> 328) must re-send FIX TE + Auto 120-60Hz + halve VSYNC_COUNT
	RefreshDecision dw1 = st.evaluate(350u, true);
	assert(dw1.action == RefreshAction::kEnter120Auto);
	assert(dw1.sendFixTe == true);
	assert(dw1.halveVsync == true);
	st.commit(dw1);
	assert(st.activePeakHz == 120u && st.vsyncHalved);

	// Sleep again, wake at low DBV=240 (<= 328) -> Manual 60Hz, no halve
	st.onSleep();
	RefreshDecision dw2 = st.evaluate(240u, true);
	assert(dw2.action == RefreshAction::kEnter60Manual);
	assert(dw2.sendFixTe == false);
	assert(dw2.halveVsync == false);
	st.commit(dw2);
	assert(st.activePeakHz == 60u && !st.vsyncHalved);
	printf("PASS testSleepWakeRestore\n");
}

int main() {
	testHalveVsyncCount();
	testPackDcsWords();
	testBrightnessCmd();
	testDbvGatingAndModes();
	testSleepWakeRestore();
	printf("ALL 5/5 nuwa panel 120Hz tests PASS\n");
	return 0;
}

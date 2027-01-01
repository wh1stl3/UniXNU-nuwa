// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host unit test for NuwaWakeRampPolicy.h (#41 + #47 smooth wake & sleep ramps).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "NuwaWakeRampPolicy.h"

static void test_short_sleep_passthrough(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	uint32_t delay = 999u;
	assert(nuwa_wake_ramp_step(&r, 328u, 1000u, &delay) == 328u);
	assert(delay == 0u);
	assert(r.last_output == 328u);
	/* Screen-off from lit level must run smooth sleep fade-out instead of hard cut (#47). */
	uint32_t out = nuwa_wake_ramp_step(&r, 0u, 1200u, &delay);
	assert(out == 328u && delay == NUWA_WAKE_RAMP_STEP_MS);
	assert(r.active == NUWA_RAMP_MODE_SLEEP);
	assert(r.sleep_ramps == 1u);
	uint64_t t = 1200u;
	uint32_t prev = out;
	unsigned steps = 0u;
	while (delay > 0u) {
		t += delay;
		out = nuwa_wake_ramp_step(&r, 0u, t, &delay);
		assert(out <= prev);
		prev = out;
		steps++;
		assert(steps < 40u);
	}
	assert(out == 0u && r.active == NUWA_RAMP_MODE_IDLE && r.last_steps >= 14u);
	assert(nuwa_wake_ramp_step(&r, 9999u, 2600u, &delay) == NUWA_WAKE_RAMP_MAX_LEVEL);
	assert(delay == 0u);
}

static void test_low_start_and_min_bypass_after_wake(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	nuwa_wake_ramp_on_panel_wake(&r, 5000u);
	uint32_t delay = 999u;
	/* Zero target while waiting clears pending_wake cleanly. */
	assert(nuwa_wake_ramp_step(&r, 0u, 5050u, &delay) == 0u);
	assert(delay == 0u);
	assert(r.pending_wake == 0u);

	/* Low target (48) must NOT skip wake ramp (#47). */
	nuwa_wake_ramp_on_panel_wake(&r, 5100u);
	assert(nuwa_wake_ramp_step(&r, 48u, 5120u, &delay) == NUWA_WAKE_RAMP_MIN_LEVEL);
	assert(delay == NUWA_WAKE_RAMP_STEP_MS);
	assert(r.active == NUWA_RAMP_MODE_WAKE);
	assert(r.wake_ramps == 1u && r.bypass_skips == 0u);
	assert(nuwa_wake_ramp_step(&r, 48u, 5320u, &delay) == 48u);
	assert(delay == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	/* Only target <= min_level (8) skips synthetic ramp. */
	nuwa_wake_ramp_on_panel_wake(&r, 6000u);
	assert(nuwa_wake_ramp_step(&r, NUWA_WAKE_RAMP_MIN_LEVEL, 6010u, &delay) == NUWA_WAKE_RAMP_MIN_LEVEL);
	assert(delay == 0u && r.active == NUWA_RAMP_MODE_IDLE && r.bypass_skips == 1u);
}

static void test_full_ease_out_curve_and_monotonicity(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	nuwa_wake_ramp_on_panel_wake(&r, 10000u);
	uint32_t delay = 0u;
	uint32_t prev = 0u;
	uint64_t t = 10020u;
	uint32_t out = nuwa_wake_ramp_step(&r, 800u, t, &delay);
	assert(out == NUWA_WAKE_RAMP_MIN_LEVEL);
	assert(delay == NUWA_WAKE_RAMP_STEP_MS);
	assert(r.active == NUWA_RAMP_MODE_WAKE);
	prev = out;

	unsigned steps = 0u;
	while (delay > 0u) {
		t += delay;
		out = nuwa_wake_ramp_step(&r, 800u, t, &delay);
		assert(out >= prev);
		assert(out <= 800u);
		prev = out;
		steps++;
		assert(steps < 40u);
	}
	assert(out == 800u);
	assert(r.active == NUWA_RAMP_MODE_IDLE);
	assert(steps >= 20u && steps <= 28u);
	assert(r.wake_ramps == 1u && r.last_steps >= 20u);

	/* Verify quadratic ease-out checkpoints: u=0.25 -> ~43.75%, u=0.5 -> 75%, u=0.75 -> ~93.75%. */
	const uint32_t q25 = nuwa_wake_ramp_ease_out_q16(50u, 200u);
	const uint32_t q50 = nuwa_wake_ramp_ease_out_q16(100u, 200u);
	const uint32_t q75 = nuwa_wake_ramp_ease_out_q16(150u, 200u);
	assert(q25 >= 28600u && q25 <= 28750u);
	assert(q50 >= 49100u && q50 <= 49200u);
	assert(q75 >= 61400u && q75 <= 61500u);
	assert(nuwa_wake_ramp_ease_out_q16(200u, 200u) == 65536u);
	assert(nuwa_wake_ramp_ease_out_q16(250u, 200u) == 65536u);
	assert(nuwa_wake_ramp_ease_out_q16(10u, 0u) == 65536u);
}

static void test_rising_target_and_interrupts(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	uint32_t delay = 0u;

	/* Rising target re-anchors smoothly from current output with ZERO jump (#47). */
	nuwa_wake_ramp_on_panel_wake(&r, 1000u);
	uint32_t v0 = nuwa_wake_ramp_step(&r, 30u, 1010u, &delay);
	assert(v0 == NUWA_WAKE_RAMP_MIN_LEVEL && delay > 0u);
	uint32_t vPre = nuwa_wake_ramp_step(&r, 30u, 1030u, &delay);
	assert(vPre > v0 && vPre <= 30u);
	uint32_t vRe = nuwa_wake_ramp_step(&r, 500u, 1040u, &delay);
	assert(vRe == vPre && delay > 0u); /* exact continuity at re-anchor tick! */
	uint32_t vMid = nuwa_wake_ramp_step(&r, 500u, 1140u, &delay);
	assert(vMid > vRe && vMid < 500u && delay > 0u);
	uint32_t vDone = nuwa_wake_ramp_step(&r, 500u, 1300u, &delay);
	assert(vDone == 500u && delay == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	/* Lowering target while still above last_output continues ramping smoothly (no snap). */
	nuwa_wake_ramp_on_panel_wake(&r, 1500u);
	(void)nuwa_wake_ramp_step(&r, 800u, 1510u, &delay);
	uint32_t lPre = nuwa_wake_ramp_step(&r, 800u, 1530u, &delay);
	assert(lPre < 400u);
	uint32_t lLow = nuwa_wake_ramp_step(&r, 500u, 1540u, &delay);
	assert(lLow >= lPre && lLow < 500u && delay > 0u && r.active == NUWA_RAMP_MODE_WAKE);
	assert(nuwa_wake_ramp_step(&r, 500u, 1800u, &delay) == 500u && delay == 0u);

	/* Proportional sleep fade: low brightness finishes quickly without 180 ms tail (#47). */
	assert(nuwa_wake_ramp_step(&r, 32u, 1900u, &delay) == 32u);
	assert(nuwa_wake_ramp_step(&r, 0u, 1910u, &delay) == 32u && delay == NUWA_WAKE_RAMP_STEP_MS);
	assert(nuwa_wake_ramp_step(&r, 0u, 1950u, &delay) == 0u && delay == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	/* Sleep request during wake ramp smoothly reverses into fade-out from last_output (#47). */
	nuwa_wake_ramp_on_panel_wake(&r, 2000u);
	(void)nuwa_wake_ramp_step(&r, 600u, 2010u, &delay);
	uint32_t mid = nuwa_wake_ramp_step(&r, 600u, 2070u, &delay);
	assert(r.active == NUWA_RAMP_MODE_WAKE && mid > NUWA_WAKE_RAMP_MIN_LEVEL);
	uint32_t s0 = nuwa_wake_ramp_step(&r, 0u, 2080u, &delay);
	assert(s0 == mid && r.active == NUWA_RAMP_MODE_SLEEP && delay > 0u);
	/* Wake request during sleep fade-out seamlessly fades back up from current level. */
	uint32_t r0 = nuwa_wake_ramp_step(&r, 700u, 2120u, &delay);
	assert(r0 > 0u && r0 <= mid && r.active == NUWA_RAMP_MODE_WAKE && delay > 0u);
	assert(nuwa_wake_ramp_step(&r, 700u, 2400u, &delay) == 700u && delay == 0u);

	/* Manual dim / decreasing target: above last_output ramps smoothly, <= last_output snaps immediately. */
	nuwa_wake_ramp_on_panel_wake(&r, 3000u);
	(void)nuwa_wake_ramp_step(&r, 800u, 3010u, &delay);
	assert(r.active == NUWA_RAMP_MODE_WAKE);
	uint32_t d0 = nuwa_wake_ramp_step(&r, 120u, 3040u, &delay);
	assert(d0 > NUWA_WAKE_RAMP_MIN_LEVEL && d0 <= 120u);
	if (d0 < 120u) {
		assert(r.active == NUWA_RAMP_MODE_WAKE && delay > 0u);
		assert(nuwa_wake_ramp_step(&r, d0, 3050u, &delay) == d0);
	}
	assert(delay == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	/* Panel sleep cancels pending_wake. */
	nuwa_wake_ramp_on_panel_wake(&r, 4000u);
	nuwa_wake_ramp_on_panel_sleep(&r);
	assert(nuwa_wake_ramp_step(&r, 500u, 4050u, &delay) == 500u);
	assert(delay == 0u && r.active == NUWA_RAMP_MODE_IDLE);
}

static void test_timeout_and_clock_backwards(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	uint32_t delay = 0u;

	nuwa_wake_ramp_on_panel_wake(&r, 1000u);
	assert(nuwa_wake_ramp_step(&r, 500u, 1000u + NUWA_WAKE_RAMP_PENDING_TIMEOUT_MS + 1u, &delay) == 500u);
	assert(delay == 0u && r.pending_wake == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	nuwa_wake_ramp_on_panel_wake(&r, 5000u);
	assert(nuwa_wake_ramp_step(&r, 500u, 4999u, &delay) == 500u);
	assert(delay == 0u && r.pending_wake == 0u && r.active == NUWA_RAMP_MODE_IDLE);

	/* Backwards timestamp during active ramp stays monotonic and bounded. */
	nuwa_wake_ramp_on_panel_wake(&r, 6000u);
	uint32_t v0 = nuwa_wake_ramp_step(&r, 700u, 6010u, &delay);
	uint32_t v1 = nuwa_wake_ramp_step(&r, 700u, 6060u, &delay);
	uint32_t v2 = nuwa_wake_ramp_step(&r, 700u, 5990u, &delay);
	assert(v0 <= v1 && v1 <= v2 && v2 <= 700u);
}

static void test_fuzz_invariants(void) {
	struct nuwa_wake_ramp r;
	nuwa_wake_ramp_init(&r);
	uint32_t rng = 0x13579bdfu;
	uint64_t now = 100000u;
	for (unsigned i = 0u; i < 20000u; ++i) {
		rng = rng * 1664525u + 1013904223u;
		const uint32_t action = rng & 15u;
		if (action == 0u) {
			nuwa_wake_ramp_on_panel_sleep(&r);
		} else if (action == 1u) {
			nuwa_wake_ramp_on_panel_wake(&r, now);
		} else {
			now += (rng >> 4) % 40u;
			const uint32_t want = (rng >> 12) % 2200u;
			uint32_t delay = 0u;
			const uint32_t out = nuwa_wake_ramp_step(&r, want, now, &delay);
			assert(out <= NUWA_WAKE_RAMP_MAX_LEVEL);
			assert(delay <= NUWA_WAKE_RAMP_STEP_MS);
		}
	}
}

int main(void) {
	test_short_sleep_passthrough();
	test_low_start_and_min_bypass_after_wake();
	test_full_ease_out_curve_and_monotonicity();
	test_rising_target_and_interrupts();
	test_timeout_and_clock_backwards();
	test_fuzz_invariants();
	printf("test_nuwa_wake_ramp_host: PASS\n");
	return 0;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan unit test for Wave 3 (#35) smooth thermal level & OPP cap slew policy.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "ThermalPolicy.h"

static void test_thermal_level_slew(void) {
	uint32_t pend = 0u, cnt = 0u;
	uint64_t last_drop = 0ull;
	/* Single spike to L1 debounced; second consecutive sample promotes. */
	assert(nuwa_thermal_level_slew_step(0u, 1u, &pend, &cnt, &last_drop, 1000ull) == 0u);
	assert(nuwa_thermal_level_slew_step(0u, 1u, &pend, &cnt, &last_drop, 1100ull) == 1u);
	/* L3+ safety emergency jumps immediately without debounce. */
	assert(nuwa_thermal_level_slew_step(1u, 3u, &pend, &cnt, &last_drop, 1200ull) == 3u);
	/* Drop is rate-limited to -1 level per 500 ms. */
	assert(nuwa_thermal_level_slew_step(3u, 0u, &pend, &cnt, &last_drop, 1300ull) == 2u);
	assert(nuwa_thermal_level_slew_step(2u, 0u, &pend, &cnt, &last_drop, 1500ull) == 2u);
	assert(nuwa_thermal_level_slew_step(2u, 0u, &pend, &cnt, &last_drop, 1800ull) == 1u);
	assert(nuwa_thermal_level_slew_step(1u, 0u, &pend, &cnt, &last_drop, 2300ull) == 0u);
	/* Recovery from L4 -> L3 must step down after 500 ms cooldown. */
	assert(nuwa_thermal_level_slew_step(4u, 3u, &pend, &cnt, &last_drop, 2900ull) == 3u);
	/* Missing GPU reading (THERMAL_NONE) preserves previously crossed thermal tier (#62: 80/84/88 C). */
	struct sheng_gpu_thermal_state gst = {};
	assert(sheng_gpu_thermal_cap_level(&gst, 79000, 0u, 8u, 1) == 8u);
	assert(sheng_gpu_thermal_cap_level(&gst, 89000, 0u, 8u, 1) == 5u);
	assert(gst.tier == 3u);
	assert(sheng_gpu_thermal_cap_level(&gst, THERMAL_NONE, 0u, 8u, 1) == 5u);
	assert(gst.tier == 3u);
	assert(sheng_gpu_thermal_cap_level(&gst, 75000, 4u, 8u, 1) == 1u);
}

static void test_opp_cap_slew(void) {
	uint64_t last = 0ull;
	/* Normal glide moves at most +/-1 OPP per 500 ms. */
	assert(nuwa_opp_cap_slew_step(8u, 5u, 1u, 8u, 0, &last, 1000ull) == 7u);
	assert(nuwa_opp_cap_slew_step(7u, 5u, 1u, 8u, 0, &last, 1200ull) == 7u);
	assert(nuwa_opp_cap_slew_step(7u, 5u, 1u, 8u, 0, &last, 1500ull) == 6u);
	/* Emergency drops immediately. */
	assert(nuwa_opp_cap_slew_step(6u, 2u, 1u, 8u, 1, &last, 1600ull) == 2u);
	/* Clamp out-of-range target. */
	assert(nuwa_opp_cap_slew_step(2u, 99u, 1u, 8u, 0, &last, 2200ull) == 3u);
	assert(nuwa_opp_cap_slew_step(3u, 0u, 1u, 8u, 0, &last, 2800ull) == 2u);
}

static void test_gpu_span_record(void) {
	uint64_t busy[4] = {10000000ull, 10000000ull, 10000000ull, 10000000ull};
	uint64_t ns[4] = {16000000ull, 16000000ull, 16000000ull, 16000000ull};
	unsigned idx = 2u;
	/* >=50 ms gap resets stale history before recording. */
	nuwa_gpu_dcvs_span_record(busy, ns, 4u, &idx, 60000000ull, 12000000ull);
	assert(idx == 1u);
	assert(busy[0] == 12000000ull && ns[0] == 60000000ull);
	assert(busy[1] == 0ull && busy[2] == 0ull && busy[3] == 0ull);
	/* busy_ns clamped to span_ns. */
	nuwa_gpu_dcvs_span_record(busy, ns, 4u, &idx, 10000000ull, 20000000ull);
	assert(busy[1] == 10000000ull && ns[1] == 10000000ull && idx == 2u);
}

static void test_fuzz_invariants(void) {
	uint32_t rng = 0xdeadbeefu;
	uint32_t lvl = 0u, pend = 0u, cnt = 0u, cap = 8u;
	uint64_t ld = 0ull, ls = 0ull, now = 1000ull;
	for (unsigned i = 0u; i < 10000u; ++i) {
		rng = rng * 1664525u + 1013904223u;
		now += (rng & 255u) * 5ull;
		const uint32_t raw = (rng >> 8) % 5u;
		lvl = nuwa_thermal_level_slew_step(lvl, raw, &pend, &cnt, &ld, now);
		assert(lvl <= 4u);
		const uint32_t tgt = 1u + ((rng >> 12) % 8u);
		cap = nuwa_opp_cap_slew_step(cap, tgt, 1u, 8u, lvl >= 3u ? 1 : 0, &ls, now);
		assert(cap >= 1u && cap <= 8u);
	}
}

static void test_gpu_dcvs_and_gold_shed_62(void) {
	static const uint32_t kMhz[9] = {0u, 220u, 295u, 348u, 401u, 475u, 550u, 615u, 680u};
	/* Demand-gated display_bound: 2% idle redraw must NOT jump to top OPP. */
	struct sheng_gpu_dcvs_decision d = sheng_gpu_dcvs_decide(
		kMhz, 8u, 2u, 1u, 2u, 8u, 0u, 0u,
		320000ull, 16000000ull, 0ull, 200u, 200u, 0ull,
		0, 1, 1, 0, 0);
	assert(d.want == 2u);
	/* Genuine 10% load with display_bound jumps straight to top OPP. */
	d = sheng_gpu_dcvs_decide(
		kMhz, 8u, 2u, 1u, 2u, 8u, 0u, 0u,
		1600000ull, 16000000ull, 0ull, 200u, 200u, 0ull,
		1, 1, 1, 0, 0);
	assert(d.want == 8u && d.reason == 1u);
	/* 65% busy jumps to top OPP (was 85%). */
	d = sheng_gpu_dcvs_decide(
		kMhz, 8u, 4u, 1u, 2u, 8u, 0u, 0u,
		10400000ull, 16000000ull, 0ull, 400u, 400u, 0ull,
		1, 1, 0, 0, 0);
	assert(d.want == 8u && d.reason == 1u);
	/* 45% mid/high load lifts at least to L6. */
	d = sheng_gpu_dcvs_decide(
		kMhz, 8u, 2u, 1u, 2u, 8u, 0u, 0u,
		7200000ull, 16000000ull, 0ull, 300u, 300u, 0ull,
		1, 1, 0, 0, 0);
	assert(d.want >= 6u);
	/* gold_shed_update_ex auto-releases parked Gold cores when d1_sum_busy >= 2200. */
	struct sheng_gold_shed_state gs = {};
	uint32_t mask = sheng_gold_shed_update_ex(&gs, 1u, 1, 1, 800u, 1, 0, 1u, 0u, 16000000ull, 900u);
	assert(mask == SHENG_CPU_MASK_SHED_A710_1 && gs.active == 1u);
	mask = sheng_gold_shed_update_ex(&gs, 1u, 1, 1, 800u, 1, 0, 3u, 0u, 16000000ull, 2200u);
	assert(mask == SHENG_CPU_MASK_ALL && gs.active == 0u);

	/* Wave 4 (#60 D7): decoupled CPU/GPU domain failsafe. */
	assert(nuwa_thermal_cpu_domain_failsafe_pct(0u, 50000, 1) == 100u);
	assert(nuwa_thermal_cpu_domain_failsafe_pct(0u, THERMAL_NONE, 1) == 75u);
	assert(nuwa_thermal_cpu_domain_failsafe_pct(1u, THERMAL_NONE, 1) == 70u);
	assert(nuwa_thermal_cpu_domain_failsafe_pct(2u, 50000, 0) == 70u);

	struct sheng_gpu_thermal_state dgst = {};
	/* Cool GPU stays unlocked even if global pressure is L2 (from hot CPU). */
	assert(nuwa_thermal_gpu_domain_cap_level_decoupled(&dgst, 55000, 2u, 8u, 1, 1) == 8u);
	/* Missing GPU sensor triggers GPU-only failsafe OPP 5. */
	assert(nuwa_thermal_gpu_domain_cap_level_decoupled(&dgst, THERMAL_NONE, 0u, 8u, 1, 1) == 5u);
	assert(nuwa_thermal_gpu_domain_cap_level_decoupled(&dgst, 55000, 0u, 8u, 1, 0) == 5u);
	/* Board-level L3/L4 still overrides GPU for safety. */
	assert(nuwa_thermal_gpu_domain_cap_level_decoupled(&dgst, 55000, 3u, 8u, 1, 1) == 4u);
	assert(nuwa_thermal_gpu_domain_cap_level_decoupled(&dgst, 55000, 4u, 8u, 1, 1) == 1u);
}

int main(void) {
	test_thermal_level_slew();
	test_opp_cap_slew();
	test_gpu_span_record();
	test_gpu_dcvs_and_gold_shed_62();
	test_fuzz_invariants();
	printf("test_nuwa_perf_thermal_policy_host: PASS\n");
	return 0;
}

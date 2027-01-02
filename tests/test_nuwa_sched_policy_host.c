/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for package/power/NuwaSchedPolicy.h and NuwaCpuFreqPolicy.h additions. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "power/NuwaSchedPolicy.h"
#include "NuwaCpuFreqPolicy.h"

static void test_dual_gate_and_panel_dark(void)
{
    /* Panel dark strictly blocks all non-RT threads even under touch/GPU/burst. */
    for (uint32_t pri = 0u; pri < NUWA_SCHED_RT_PRI; ++pri) {
        assert(!nuwa_prime_dual_gate_pick(pri, 3u, true, true, true, true, true, true));
    }
    /* RT (>= 97) always admitted to idle Prime 7. */
    assert(nuwa_prime_dual_gate_pick(97u, 0u, true, false, false, false, true, true));
    assert(nuwa_prime_dual_gate_pick(97u, 0u, false, false, false, false, true, true));

    /* Busy Prime never picked. */
    assert(!nuwa_prime_dual_gate_pick(46u, 2u, false, true, true, true, true, false));

    /* Quiet bright screen: non-GPU-render threads stay off Prime 7. */
    assert(!nuwa_prime_dual_gate_pick(46u, 1u, false, false, false, false, true, true));
    assert(nuwa_prime_dual_gate_pick(46u, 3u, false, false, false, false, true, true));

    /* Gate 1 (interactive): touch/GPU lease admits FG/UI (>= 37 or role >= 1). */
    assert(nuwa_prime_dual_gate_pick(37u, 0u, false, true, false, false, true, true));
    assert(nuwa_prime_dual_gate_pick(31u, 1u, false, false, true, false, true, true));
    assert(!nuwa_prime_dual_gate_pick(31u, 0u, false, true, false, false, true, true));

    /* Gate 2 (compute burst): admits default..79, excludes housekeeping >= 80 and BG. */
    assert(nuwa_prime_dual_gate_pick(31u, 0u, false, false, false, true, true, true));
    assert(nuwa_prime_dual_gate_pick(79u, 0u, false, false, false, true, true, true));
    assert(!nuwa_prime_dual_gate_pick(80u, 0u, false, false, false, true, true, true));
}

static void test_bg_iso_and_hint_override(void)
{
    assert(nuwa_prime_bg_blocked(20u, true, false));
    assert(!nuwa_prime_bg_blocked(21u, true, false));
    /* During burst, ceiling drops to 10 so pri 11..20 utility threads aren't starved. */
    assert(!nuwa_prime_bg_blocked(15u, true, true));
    assert(nuwa_prime_bg_blocked(10u, true, true));
    assert(!nuwa_prime_bg_blocked(97u, true, false));
    assert(!nuwa_prime_bg_blocked(5u, false, false));

    const uint64_t gold_and_prime = NUWA_CPU_GOLD_MASK | NUWA_CPU_PRIME_BIT;
    /* Override Prime hint when dark / BG / quiet bright. */
    assert(nuwa_prime_should_override_hint(7u, gold_and_prime, 46u, 1u, true, true, false, false, true));
    assert(nuwa_prime_should_override_hint(7u, gold_and_prime, 15u, 0u, false, false, false, false, true));
    assert(nuwa_prime_should_override_hint(7u, gold_and_prime, 31u, 0u, false, false, false, false, true));
    /* Do NOT override when no Gold idle fallback (avoid starvation). */
    assert(!nuwa_prime_should_override_hint(7u, NUWA_CPU_PRIME_BIT, 46u, 1u, true, false, false, false, true));
    /* Do NOT override Gold hint. */
    assert(!nuwa_prime_should_override_hint(3u, gold_and_prime, 46u, 1u, true, false, false, false, true));
}

static void test_upmigrate(void)
{
    /* Gold 3..6 with eff_pri 31..79 up-migrates only when !dark && compute_burst && prime_idle. */
    for (uint32_t c = 3u; c <= 6u; ++c) {
        assert(nuwa_prime_should_upmigrate(c, 31u, false, true, true, true));
        assert(nuwa_prime_should_upmigrate(c, 79u, false, true, true, true));
        assert(!nuwa_prime_should_upmigrate(c, 80u, false, true, true, true));
        assert(!nuwa_prime_should_upmigrate(c, 10u, false, true, true, true));
        assert(!nuwa_prime_should_upmigrate(c, 46u, true, true, true, true));
        assert(!nuwa_prime_should_upmigrate(c, 46u, false, false, true, true));
        assert(!nuwa_prime_should_upmigrate(c, 46u, false, true, false, true));
    }
    assert(!nuwa_prime_should_upmigrate(0u, 46u, false, true, true, true));
    assert(!nuwa_prime_should_upmigrate(2u, 46u, false, true, true, true));
    assert(!nuwa_prime_should_upmigrate(7u, 46u, false, true, true, true));
}

static void test_idle_cpu_rotation(void)
{
    /* E cluster rotates 0 -> 1 -> 2 -> 0. */
    assert(nuwa_sched_pick_e_idle_cpu(NUWA_CPU_E_MASK, -1) == 0);
    assert(nuwa_sched_pick_e_idle_cpu(NUWA_CPU_E_MASK, 0) == 1);
    assert(nuwa_sched_pick_e_idle_cpu(NUWA_CPU_E_MASK, 1) == 2);
    assert(nuwa_sched_pick_e_idle_cpu(NUWA_CPU_E_MASK, 2) == 0);

    /* FG/UI prefers A715 (3..4) rotation. */
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_GOLD_MASK, NUWA_CPU_GOLD_MASK, 46u, 2u, 3, false, false, false, false, false, true) == 4);
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_GOLD_MASK, NUWA_CPU_GOLD_MASK, 46u, 2u, 4, false, false, false, false, false, true) == 3);

    /* Low-power / default pri prefers A710 (5..6) rotation. */
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_GOLD_MASK, NUWA_CPU_GOLD_MASK, 31u, 0u, 5, false, false, false, false, false, true) == 6);
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_GOLD_MASK, NUWA_CPU_GOLD_MASK, 46u, 2u, 5, true, false, false, false, false, true) == 6);

    /* Gold shed mask (0xBF = CPU 6 parked): falls back cleanly to CPU 5 then A715. */
    assert(nuwa_sched_pick_p_idle_cpu(0x38ULL, 0x38ULL, 31u, 0u, 5, false, false, false, false, false, true) == 5);
    assert(nuwa_sched_pick_p_idle_cpu(0x18ULL, 0x18ULL, 31u, 0u, 3, false, false, false, false, false, true) == 4);

    /* Panel dark + only Prime 7 idle + Gold online -> returns -1 (no deadlock). */
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_PRIME_BIT, NUWA_CPU_GOLD_MASK, 46u, 2u, 3, false, true, true, true, true, true) == -1);
    /* Panel dark + only Prime 7 idle + NO Gold online -> must return 7 (avoid deadlock). */
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_PRIME_BIT, 0ULL, 46u, 2u, 3, false, true, true, true, true, true) == 7);
}

static void test_work_interval_and_cpufreq(void)
{
    assert(nuwa_wi_classify_interactive(NUWA_WI_TYPE_CA_RENDER) == 0);
    assert(nuwa_wi_classify_interactive(NUWA_WI_TYPE_CA_CLIENT) == 1);
    assert(nuwa_wi_classify_interactive(NUWA_WI_TYPE_HID_DELIVERY) == 2);
    assert(nuwa_wi_classify_interactive(NUWA_WI_TYPE_COMPOSITOR) == 3);
    assert(nuwa_wi_classify_interactive(0x1UL << 28) == -1);

    struct nuwa_wi_frame_tracker tr;
    memset(&tr, 0, sizeof(tr));
    /* Sparse 10 Hz static clock (100 ms gap) never arms continuous run. */
    assert(!nuwa_wi_frame_run_update(&tr, 0, 100000000ULL));
    assert(!nuwa_wi_frame_run_update(&tr, 0, 200000000ULL));
    assert(!nuwa_wi_frame_run_update(&tr, 0, 300000000ULL));

    /* 120 Hz (8.3 ms gap) arms on 2nd frame; <4 ms duplicate keeps state. */
    assert(nuwa_wi_frame_run_update(&tr, 0, 308300000ULL));
    assert(nuwa_wi_frame_run_update(&tr, 0, 310000000ULL));

    /* Overrun check: >= 85% budget or finish > deadline. */
    assert(!nuwa_wi_is_overrun(1000ULL, 1500ULL, 2000ULL));
    assert(nuwa_wi_is_overrun(1000ULL, 1850ULL, 2000ULL));
    assert(nuwa_wi_is_overrun(1000ULL, 2100ULL, 2000ULL));
    assert(!nuwa_wi_is_overrun(1000ULL, 2100ULL, 0ULL));
    assert(!nuwa_wi_is_overrun(2000ULL, 2100ULL, 1000ULL));

    /* Wave 4 (#62): 50% half-frame rush (~4.17 ms at 120 Hz). */
    assert(!nuwa_wi_is_half_frame_rush(1000ULL, 1499ULL, 2000ULL));
    assert(nuwa_wi_is_half_frame_rush(1000ULL, 1500ULL, 2000ULL));
    assert(nuwa_wi_is_half_frame_rush(1000ULL, 1800ULL, 2000ULL));
    assert(!nuwa_wi_should_rush(0, false, true, false));
    assert(nuwa_wi_should_rush(0, true, true, false));
    assert(nuwa_wi_should_rush(0, false, true, true));
    assert(!nuwa_wi_should_rush(0, true, false, true));

    assert(NUWA_CPUFREQ_TOUCH_BOOST_MS == 500u);
    assert(NUWA_CPUFREQ_COOLDOWN_FLOOR_PCT == 50u);
    assert(NUWA_CPUFREQ_COOLDOWN_NS == 350000000ULL);
    assert(NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS == 200000000ULL);
    assert(nuwa_cpufreq_wi_boost_active(0, 1, 1) == 0);
    assert(nuwa_cpufreq_wi_boost_active(1, 0, 0) == 0);
    assert(nuwa_cpufreq_wi_boost_active(1, 1, 0) == 1);
    assert(nuwa_cpufreq_wi_boost_active(1, 0, 1) == 1);
}

static void test_conn_tg_matching(void)
{
    assert(nuwa_conn_tg_match_name("airportd") && nuwa_conn_tg_should_steer_e("airportd"));
    assert(nuwa_conn_tg_match_name("wifid") && !nuwa_conn_tg_should_steer_e("wifid"));
    assert(nuwa_conn_tg_match_name("/usr/sbin/bluetoothd") && !nuwa_conn_tg_should_steer_e("bluetoothd"));
    assert(nuwa_conn_tg_match_name("sharingd") && nuwa_conn_tg_should_steer_e("sharingd"));
    assert(nuwa_conn_tg_match_name("wifip2pd") && nuwa_conn_tg_should_steer_e("wifip2pd"));
    assert(nuwa_conn_tg_match_name("mDNSResponder") && nuwa_conn_tg_should_steer_e("mDNSResponder"));
    assert(nuwa_conn_tg_match_name("configd") && nuwa_conn_tg_should_steer_e("configd"));
    /* Wave 8 Direction C: noisy background daemons steered to E cluster. */
    assert(nuwa_conn_tg_match_name("trustd") && nuwa_conn_tg_should_steer_e("trustd"));
    assert(nuwa_conn_tg_match_name("cloudd") && nuwa_conn_tg_should_steer_e("cloudd"));
    assert(nuwa_conn_tg_match_name("accountsd") && nuwa_conn_tg_should_steer_e("accountsd"));
    assert(nuwa_conn_tg_match_name("amsaccountsd") && nuwa_conn_tg_should_steer_e("amsaccountsd"));
    assert(nuwa_conn_tg_match_name("amsengagementd") && nuwa_conn_tg_should_steer_e("amsengagementd"));
    assert(nuwa_conn_tg_match_name("biomed") && nuwa_conn_tg_should_steer_e("biomed"));
    assert(nuwa_conn_tg_match_name("contextstored") && nuwa_conn_tg_should_steer_e("contextstored"));
    assert(nuwa_conn_tg_match_name("routined") && nuwa_conn_tg_should_steer_e("routined"));
    assert(nuwa_conn_tg_match_name("fileproviderd") && nuwa_conn_tg_should_steer_e("fileproviderd"));
    assert(nuwa_conn_tg_match_name("PerfPowerService") && nuwa_conn_tg_should_steer_e("PerfPowerService"));
    assert(nuwa_conn_tg_match_name("symptomsd") && nuwa_conn_tg_should_steer_e("symptomsd"));
    assert(nuwa_conn_tg_match_name("linkd") && nuwa_conn_tg_should_steer_e("linkd"));
    assert(nuwa_conn_tg_match_name("remindd") && nuwa_conn_tg_should_steer_e("remindd"));
    assert(nuwa_conn_tg_match_name("dataaccessd") && nuwa_conn_tg_should_steer_e("dataaccessd"));
    assert(nuwa_conn_tg_match_name("chronod") && nuwa_conn_tg_should_steer_e("chronod"));
    assert(nuwa_conn_tg_match_name("homed") && nuwa_conn_tg_should_steer_e("homed"));
    assert(nuwa_conn_tg_match_name("nsurlsessiond") && nuwa_conn_tg_should_steer_e("nsurlsessiond"));
    assert(nuwa_conn_tg_match_name("securityd") && nuwa_conn_tg_should_steer_e("securityd"));
    /* coreaudiod is isolated for STRICT_TIMERS, NEVER steered to E cluster. */
    assert(nuwa_conn_tg_match_name("coreaudiod"));
    assert(!nuwa_conn_tg_should_steer_e("coreaudiod"));
    assert(!nuwa_conn_tg_match_name(NULL));
    assert(!nuwa_conn_tg_match_name(""));
    assert(!nuwa_conn_tg_match_name("SpringBoard"));
    assert(!nuwa_conn_tg_match_name("backboardd"));
    assert(!nuwa_conn_tg_match_name("audiomxd"));
}

static void test_fuzz_invariants(void)
{
    uint32_t rng = 0x51a7c0deu;
    for (int i = 0; i < 100000; ++i) {
        rng = rng * 1664525u + 1013904223u;
        uint64_t idle_map = (uint64_t)(rng & 0xf8u);
        uint64_t other_on = (uint64_t)((rng >> 8) & 0x78u);
        uint32_t pri = (rng >> 12) % 105u;
        uint32_t role = (rng >> 19) & 3u;
        int last = (int)((rng >> 21) & 7u) - 1;
        bool lp = (rng >> 24) & 1u;
        bool dark = (rng >> 25) & 1u;
        bool touch = (rng >> 26) & 1u;
        bool gpu = (rng >> 27) & 1u;
        bool burst = (rng >> 28) & 1u;
        bool bg_iso = (rng >> 29) & 1u;
        int cpu = nuwa_sched_pick_p_idle_cpu(idle_map, other_on, pri, role, last,
                                             lp, dark, touch, gpu, burst, bg_iso);
        if (cpu >= 0) {
            assert((idle_map & (1ULL << (unsigned)cpu)) != 0ULL);
            if (dark && other_on != 0ULL && pri < NUWA_SCHED_RT_PRI) {
                assert(cpu != (int)NUWA_CPU_PRIME);
            }
        }
    }
}

static void test_prime_gpu_lease_unified_role(void)
{
    /* Both hint override and pick_p_idle must reserve Prime X3 for role >= 3 when gpu_lease is active. */
    assert(nuwa_prime_should_override_hint(7u, NUWA_CPU_GOLD_MASK | NUWA_CPU_PRIME_BIT, 46u, 2u, false, true, true, false, true) == true);
    assert(nuwa_prime_should_override_hint(7u, NUWA_CPU_GOLD_MASK | NUWA_CPU_PRIME_BIT, 46u, 3u, false, true, true, false, true) == false);
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_PRIME_BIT, NUWA_CPU_GOLD_MASK, 46u, 2u, -1, false, false, true, true, false, true) == -1);
    assert(nuwa_sched_pick_p_idle_cpu(NUWA_CPU_PRIME_BIT, NUWA_CPU_GOLD_MASK, 46u, 3u, -1, false, false, true, true, false, true) == 7);
}

int main(void)
{
    test_dual_gate_and_panel_dark();
    test_bg_iso_and_hint_override();
    test_upmigrate();
    test_idle_cpu_rotation();
    test_work_interval_and_cpufreq();
    test_conn_tg_matching();
    test_fuzz_invariants();
    test_prime_gpu_lease_unified_role();
    puts("TEST_NUWA_SCHED_POLICY PASS");
    return 0;
}

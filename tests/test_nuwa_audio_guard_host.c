/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host unit test (ASan+UBSan) for NuwaAudioGuard.h, NuwaAudioPolicy.h, and NuwaCs35l41.h/.c */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "NuwaAudioGuard.h"
#include "NuwaAudioPolicy.h"
#include "NuwaCs35l41.h"

static double sine_rms_db(uint32_t hz, uint32_t frames, double amp, uint32_t ch_hz, uint32_t settle_frames)
{
    NuwaAudioGuardState g;
    nuwa_audio_guard_init(&g, ch_hz, ch_hz);
    int16_t buf[480 * 2];
    uint32_t done = 0;
    double sum_sq = 0.0;
    uint32_t meas = 0;
    while (done < frames) {
        uint32_t n = frames - done;
        if (n > 480u) n = 480u;
        for (uint32_t i = 0; i < n; ++i) {
            double t = (double)(done + i) / 48000.0;
            int16_t s = (int16_t)(amp * 32767.0 * sin(2.0 * 3.14159265358979323846 * hz * t));
            buf[2u * i] = s;
            buf[2u * i + 1u] = s;
        }
        nuwa_audio_guard_process(&g, buf, n, 32767u);
        for (uint32_t i = 0; i < n; ++i) {
            if (done + i >= settle_frames) {
                double v = (double)buf[2u * i] / 32768.0;
                sum_sq += v * v;
                meas++;
            }
        }
        done += n;
    }
    assert(meas > 0);
    double rms = sqrt(sum_sq / (double)meas);
    double in_rms = amp / sqrt(2.0);
    return 20.0 * log10(rms / in_rms);
}

static void test_hpf(void)
{
    double att50_200 = sine_rms_db(50u, 9600u, 0.2, 200u, 4800u);
    double att1k_200 = sine_rms_db(1000u, 9600u, 0.2, 200u, 4800u);
    double att50_120 = sine_rms_db(50u, 9600u, 0.2, 120u, 4800u);
    double att1k_120 = sine_rms_db(1000u, 9600u, 0.2, 120u, 4800u);
    printf("HPF: 50Hz@200=%.2fdB 1kHz@200=%.2fdB 50Hz@120=%.2fdB 1kHz@120=%.2fdB\n",
           att50_200, att1k_200, att50_120, att1k_120);
    assert(att50_200 <= -15.0);
    assert(fabs(att1k_200) < 0.8);
    assert(att50_120 <= -10.0);
    assert(fabs(att1k_120) < 0.8);
}

static void test_drc_limiter_and_power(void)
{
    NuwaAudioGuardState g;
    nuwa_audio_guard_init(&g, 200u, 120u);
    int16_t buf[480 * 2];
    int16_t max_out = 0;
    for (int blk = 0; blk < 120; ++blk) { /* ~1.2 s full-scale 1 kHz */
        for (uint32_t i = 0; i < 480u; ++i) {
            double t = (double)(blk * 480 + (int)i) / 48000.0;
            int16_t s = (int16_t)(32767.0 * sin(2.0 * 3.14159265358979323846 * 1000.0 * t));
            buf[2u * i] = s;
            buf[2u * i + 1u] = s;
        }
        nuwa_audio_guard_process(&g, buf, 480u, 32767u);
        for (uint32_t i = 0; i < 960u; ++i) {
            int32_t a = buf[i] < 0 ? -(int32_t)buf[i] : (int32_t)buf[i];
            if (a > max_out) max_out = (int16_t)a;
        }
    }
    assert(g.clipped_samples == 0u);
    assert(max_out <= (int16_t)NUWA_AG_DRC_CEILING);
    assert(g.limited_samples > 0u);
    assert(g.power_gain_q30 < (uint64_t)NUWA_AG_ONE);
    printf("DRC_LIM: max_out=%d clipped=%u limited=%u power_gain_q30=%llu\n",
           max_out, g.clipped_samples, g.limited_samples, (unsigned long long)g.power_gain_q30);
}

static void test_spin_and_depop(void)
{
    int16_t pcm[480 * 2];
    for (uint32_t i = 0; i < 480u; ++i) {
        pcm[2u * i] = 1000;
        pcm[2u * i + 1u] = -2000;
    }
    nuwa_audio_apply_spin(pcm, 480u, 0u);
    assert(pcm[0] == 1000 && pcm[1] == -2000);
    nuwa_audio_apply_spin(pcm, 480u, 1u);
    assert(pcm[0] == -2000 && pcm[1] == 1000);

    NuwaAudioGuardState g;
    nuwa_audio_guard_init(&g, 0u, 0u);
    nuwa_audio_guard_start_fade_in(&g);
    for (uint32_t i = 0; i < 480u; ++i) {
        pcm[2u * i] = 4000;
        pcm[2u * i + 1u] = 4000;
    }
    nuwa_audio_guard_process(&g, pcm, 480u, 32767u);
    assert(pcm[0] == 0);
    assert(pcm[2u * 479u] > 3500);
}

static void test_locksound_cursor(void)
{
    /* Cold start with 2048 frames written must NOT skip to cpos - 480 */
    assert(nuwa_audio_ioa2_start_pos(2048u, 4096u, 480u) == 0u);
    assert(nuwa_audio_ioa2_start_pos(4095u, 4096u, 480u) == 0u);
    assert(nuwa_audio_ioa2_start_pos(5000u, 4096u, 480u) == 5000u - (4096u - 480u));

    /* Short lock sound of 3800 frames (> 3616!) must be read from 0 with zero drop */
    uint64_t pos = 0;
    uint32_t take = nuwa_audio_ioa2_plan_read(3800u, &pos, 1, 1, 4096u, 480u);
    assert(pos == 0u && take == 480u);
    pos += take;
    take = nuwa_audio_ioa2_plan_read(3800u, &pos, 0, 1, 4096u, 480u);
    assert(pos == 480u && take == 480u);

    /* True wrap (>= 4096) resyncs safely */
    pos = 0;
    take = nuwa_audio_ioa2_plan_read(5000u, &pos, 0, 1, 4096u, 480u);
    assert(pos == 5000u - (4096u - 480u) && take == 480u);
}

static void test_eint_fault_and_gain_prog(void)
{
    NuwaAmpFaultState s;
    nuwa_amp_fault_init(&s);
    assert(s.gainDb == 18u);
    for (int i = 0; i < 5; ++i) {
        assert(nuwa_amp_fault_update(&s, NUWA_CS35L41_EINT1_TEMP_WARN) == NuwaAmpFaultStepDown);
    }
    assert(s.gainDb == 8u);
    assert(nuwa_amp_fault_update(&s, NUWA_CS35L41_EINT1_TEMP_WARN) == NuwaAmpFaultStop);
    for (int i = 0; i < 7; ++i) assert(nuwa_amp_fault_update(&s, 0u) == NuwaAmpFaultNone);
    assert(nuwa_amp_fault_update(&s, 0u) == NuwaAmpFaultRecover);
    assert(s.gainDb == 10u);
    assert(nuwa_amp_fault_update(&s, 0x80000000u) == NuwaAmpFaultStop);

    Cs35Step st[4];
    assert(cs35_gain_program(st, 21u) == 0u);
    assert(cs35_gain_program(st, 14u) == 1u);
    assert(st[0].reg == 0x6c04u && st[0].mask == 0x3e0u && st[0].value == (14u << 5));
}

static void test_cs35_power_up_pop_free_sequence(void)
{
    Cs35Step st[CS35_MAX_STEPS];
    unsigned n = cs35_power_up_program(st);
    assert(n > 6u && n <= CS35_MAX_STEPS);

    int mute_idx = -1, pwr1_idx = -1, pwr2_idx = -1, dac_on_idx = -1, unmute_idx = -1;
    uint32_t delay_between_pwr1_and_unmute = 0u;
    for (unsigned i = 0; i < n; ++i) {
        if (st[i].op == Cs35Update && st[i].reg == 0x6000u) {
            if (st[i].value == ((0x4cfu << 3) | 4u) && mute_idx < 0) mute_idx = (int)i;
            if (st[i].value == 4u) unmute_idx = (int)i;
        }
        if (st[i].op == Cs35Update && st[i].reg == 0x2014u && st[i].value == 1u) pwr1_idx = (int)i;
        if (st[i].op == Cs35Update && st[i].reg == 0x2018u && st[i].value == 1u) pwr2_idx = (int)i;
        if (st[i].op == Cs35Update && st[i].reg == 0x4c00u && st[i].value == 0x08u) dac_on_idx = (int)i;
        if (pwr1_idx >= 0 && unmute_idx < 0 && st[i].op == Cs35DelayMs) {
            delay_between_pwr1_and_unmute += st[i].value;
        }
    }
    assert(mute_idx >= 0 && mute_idx < pwr1_idx);
    assert(pwr1_idx < pwr2_idx && pwr2_idx < dac_on_idx && dac_on_idx < unmute_idx);
    assert(delay_between_pwr1_and_unmute >= 20u);
}

static void test_rapid_restart_zero_step(void)
{
    NuwaAudioGuardState g;
    nuwa_audio_guard_init(&g, 200u, 120u);
    int16_t pcm[480 * 2];
    /* Prime filters with a loud burst (simulates previous sound before stopIO). */
    for (uint32_t i = 0; i < 480u; ++i) {
        pcm[2u * i] = 28000;
        pcm[2u * i + 1u] = -28000;
    }
    nuwa_audio_guard_process(&g, pcm, 480u, 32767u);
    /* Rapid restart: reset filter history + start 10 ms fade-in with 1 kHz tone. */
    nuwa_audio_guard_reset_filters(&g);
    nuwa_audio_guard_start_fade_in(&g);
    for (uint32_t i = 0; i < 480u; ++i) {
        double t = (double)i / 48000.0;
        int16_t s = (int16_t)(16000.0 * sin(2.0 * 3.14159265358979323846 * 1000.0 * t));
        pcm[2u * i] = s;
        pcm[2u * i + 1u] = s;
    }
    nuwa_audio_guard_process(&g, pcm, 480u, 32767u);
    assert(pcm[0] == 0 && pcm[1] == 0);
    assert(g.clipped_samples == 0u);
    int16_t peak_tail = 0;
    for (uint32_t i = 400u; i < 480u; ++i) {
        int16_t a = pcm[2u * i] < 0 ? (int16_t)-pcm[2u * i] : pcm[2u * i];
        if (a > peak_tail) peak_tail = a;
    }
    assert(peak_tail > 10000);
}

int main(void)
{
    test_hpf();
    test_drc_limiter_and_power();
    test_spin_and_depop();
    test_locksound_cursor();
    test_eint_fault_and_gain_prog();
    test_cs35_power_up_pop_free_sequence();
    test_rapid_restart_zero_step();
    printf("TEST_NUWA_AUDIO_GUARD PASS\n");
    return 0;
}

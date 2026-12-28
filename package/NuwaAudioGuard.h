/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C integer speaker protection DSP for nuwa (2x CS35L41 at 48 kHz stereo).
 * Adapted from nx789j-hakios-ios26 patches/xnu-12377/added/bsd/dev/redwood_guard.c
 * and redwood_speaker_dsp.h (zero floating point, -mgeneral-regs-only safe):
 *   - Per-channel Q30 2nd-order Butterworth HPF (120 Hz bottom main / 200 Hz top earpiece)
 *   - Stereo-linked -6 dBFS soft-knee DRC (2.5:1) + zero-clip peak limiter (-0.5 dBFS ceiling)
 *   - Three-window RMS power guard (0.2 s / 3 s / 60 s)
 *   - Smooth per-sample Q15 volume ramp + 10 ms (480 frame) de-pop fade-in/out
 *   - Optional landscape L/R stereo swap (audio_spin) */
#ifndef NUWA_AUDIO_GUARD_H
#define NUWA_AUDIO_GUARD_H

#include <stdint.h>

#define NUWA_AG_ONE             (1LL << 30)
#define NUWA_AG_FULL_SCALE      32768
#define NUWA_AG_DRC_THRESH      14636u  /* -7.0 dBFS in int16 amplitude */
#define NUWA_AG_DRC_CEILING     25900u  /* -2.0 dBFS zero-clip ceiling (prevents resonant buzz @ +18 dB analog gain) */
#define NUWA_AG_DEPOP_FRAMES    480u    /* 10 ms @ 48 kHz */
#define NUWA_AG_RMS_FRAMES      9600u   /* 0.2 s */
#define NUWA_AG_FAST_FRAMES     144000u /* 3 s */
#define NUWA_AG_SLOW_FRAMES     2880000u /* 60 s */
#define NUWA_AG_RMS_LIMIT_SQ    (1ULL << 28) /* -6 dB below full-scale square (0.25) in Q30 */
#define NUWA_AG_FAST_LIMIT_SQ   (1ULL << 27) /* -9 dB (0.125) in Q30 */
#define NUWA_AG_SLOW_LIMIT_SQ   (1ULL << 26) /* -12 dB (0.0625) in Q30 */
#define NUWA_AG_PEAK_REL_SHIFT  11u     /* ~43 ms @ 48 kHz */

typedef struct {
    uint32_t hpf_hz[2];          /* 0=bypass, 120 or 200 */
    uint32_t swap_lr;            /* audio_spin: 0=normal, 1=swap L/R */
    int64_t  x1[2], x2[2];       /* HPF history in 1/256 sample units */
    int64_t  y1[2], y2[2];
    uint64_t rms[2], fast[2], slow[2];
    uint64_t power_gain_q30;     /* current power guard gain in Q30 */
    uint32_t peak_env_q16;       /* peak limiter envelope (sample * 65536) */
    uint32_t drc_env_q16;        /* DRC gain envelope in Q16 (65536 = 1.0) */
    uint32_t vol_cur_q15;        /* smoothed current volume in Q15 */
    uint32_t fade_pos;           /* 0..NUWA_AG_DEPOP_FRAMES */
    uint32_t fade_dir;           /* 0=none/steady, 1=fade-in, 2=fade-out */
    uint32_t clipped_samples;
    uint32_t limited_samples;
    uint32_t blocks;
} NuwaAudioGuardState;

static inline uint64_t nuwa_ag_isqrt(uint64_t v)
{
    uint64_t root = 0, bit = 1ULL << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
        bit >>= 2;
    }
    return root;
}

static inline void nuwa_audio_guard_init(NuwaAudioGuardState *g, uint32_t ch0_hz, uint32_t ch1_hz)
{
    if (!g) return;
    uint8_t *p = (uint8_t *)g;
    for (unsigned i = 0; i < sizeof(*g); ++i) p[i] = 0;
    g->hpf_hz[0] = (ch0_hz == 120u || ch0_hz == 200u || ch0_hz == 0u) ? ch0_hz : 200u;
    g->hpf_hz[1] = (ch1_hz == 120u || ch1_hz == 200u || ch1_hz == 0u) ? ch1_hz : 120u;
    g->power_gain_q30 = (uint64_t)NUWA_AG_ONE;
    g->drc_env_q16 = 65536u;
    g->vol_cur_q15 = 32767u;
    g->fade_pos = NUWA_AG_DEPOP_FRAMES;
    g->fade_dir = 0u;
}

static inline void nuwa_audio_guard_start_fade_in(NuwaAudioGuardState *g)
{
    if (!g) return;
    g->fade_pos = 0u;
    g->fade_dir = 1u;
}

static inline void nuwa_audio_guard_start_fade_out(NuwaAudioGuardState *g)
{
    if (!g) return;
    g->fade_pos = NUWA_AG_DEPOP_FRAMES;
    g->fade_dir = 2u;
}

static inline void nuwa_audio_guard_reset_filters(NuwaAudioGuardState *g)
{
    if (!g) return;
    for (int c = 0; c < 2; ++c) {
        g->x1[c] = g->x2[c] = g->y1[c] = g->y2[c] = 0;
    }
    g->peak_env_q16 = 0u;
    g->drc_env_q16 = 65536u;
    g->power_gain_q30 = (uint64_t)NUWA_AG_ONE;
}

/* RBJ 2nd-order Butterworth HPF @ 48 kHz, Q=1/sqrt(2), Q30 (from redwood_guard.c). */
static inline int32_t nuwa_ag_hpf_sample(NuwaAudioGuardState *g, int ch, int32_t in_q8)
{
    const uint32_t hz = g->hpf_hz[ch];
    if (hz == 0u) return in_q8;
    int64_t b0, b1, b2, a1, a2;
    if (hz == 120u) {
        b0 = 1061881538LL; b1 = -2123763076LL; b2 = 1061881538LL;
        a1 = -2123632067LL; a2 = 1050152262LL;
    } else {
        b0 = 1054047540LL; b1 = -2108095079LL; b2 = 1054047540LL;
        a1 = -2107733822LL; a2 = 1034714513LL;
    }
    const int64_t x0 = (int64_t)in_q8;
    int64_t acc = b0 * x0 + b1 * g->x1[ch] + b2 * g->x2[ch]
                - a1 * g->y1[ch] - a2 * g->y2[ch];
    const int64_t y0 = acc >> 30;
    g->x2[ch] = g->x1[ch];
    g->x1[ch] = x0;
    g->y2[ch] = g->y1[ch];
    g->y1[ch] = y0;
    if (y0 > (65535LL << 8)) return (65535 << 8);
    if (y0 < -(65535LL << 8)) return -(65535 << 8);
    return (int32_t)y0;
}

static inline void nuwa_audio_apply_spin(int16_t *pcm, uint32_t frames, uint32_t swap_lr)
{
    if (!pcm || !swap_lr) return;
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t t = pcm[2u * i];
        pcm[2u * i] = pcm[2u * i + 1u];
        pcm[2u * i + 1u] = t;
    }
}

static inline uint64_t nuwa_ag_power_gain(uint64_t avg_sq, uint64_t limit_sq)
{
    if (avg_sq <= limit_sq || avg_sq == 0u) return (uint64_t)NUWA_AG_ONE;
    /* gain = sqrt(limit_sq / avg_sq) in Q30 */
    const uint64_t num = limit_sq << 20;
    const uint64_t q = num / avg_sq; /* Q20 */
    return nuwa_ag_isqrt(q) << 20;   /* Q10 -> Q30 */
}

/* Process interleaved 16-bit stereo PCM in place.
 * target_vol_q15: desired volume scale 0..32767 (smoothly ramped per-sample). */
static inline void nuwa_audio_guard_process(
    NuwaAudioGuardState *g,
    int16_t *pcm,
    uint32_t frames,
    uint16_t target_vol_q15)
{
    if (!g || !pcm || frames == 0u) return;
    g->blocks++;

    const uint32_t tv = target_vol_q15 > 32767u ? 32767u : target_vol_q15;
    const uint64_t prev_gain = g->power_gain_q30;
    uint64_t sum_sq[2] = {0u, 0u};

    /* Pass 1: smooth volume ramp + per-channel HPF (store Q8 samples in place? use small loop) */
    const int32_t vol_start = (int32_t)g->vol_cur_q15;
    const int32_t vol_diff  = (int32_t)tv - vol_start;

    uint64_t target_gain_q30 = (uint64_t)NUWA_AG_ONE;
    /* Use current tracked power averages to compute block target gain smoothly. */
    for (int c = 0; c < 2; ++c) {
        uint64_t g0 = nuwa_ag_power_gain(g->rms[c],  NUWA_AG_RMS_LIMIT_SQ);
        uint64_t g1 = nuwa_ag_power_gain(g->fast[c], NUWA_AG_FAST_LIMIT_SQ);
        uint64_t g2 = nuwa_ag_power_gain(g->slow[c], NUWA_AG_SLOW_LIMIT_SQ);
        if (g0 < target_gain_q30) target_gain_q30 = g0;
        if (g1 < target_gain_q30) target_gain_q30 = g1;
        if (g2 < target_gain_q30) target_gain_q30 = g2;
    }

    for (uint32_t i = 0; i < frames; ++i) {
        /* Per-sample linear volume ramp across block (~10 ms for 480 frames) */
        const uint32_t v_q15 = (uint32_t)(vol_start + (int32_t)(((int64_t)vol_diff * (int64_t)(i + 1u)) / (int64_t)frames));
        /* De-pop fade multiplier in Q15 (0..32767) */
        uint32_t fade_q15 = 32767u;
        if (g->fade_dir == 1u) {
            if (g->fade_pos < NUWA_AG_DEPOP_FRAMES) {
                fade_q15 = (uint32_t)((g->fade_pos * 32767u) / NUWA_AG_DEPOP_FRAMES);
                g->fade_pos++;
            } else {
                g->fade_dir = 0u;
            }
        } else if (g->fade_dir == 2u) {
            if (g->fade_pos > 0u) {
                g->fade_pos--;
                fade_q15 = (uint32_t)((g->fade_pos * 32767u) / NUWA_AG_DEPOP_FRAMES);
            } else {
                fade_q15 = 0u;
            }
        }

        const int32_t sl_raw = ((int32_t)pcm[2u * i]      * (int32_t)v_q15) >> 15;
        const int32_t sr_raw = ((int32_t)pcm[2u * i + 1u] * (int32_t)v_q15) >> 15;

        int32_t l_q8 = nuwa_ag_hpf_sample(g, 0, sl_raw * 256);
        int32_t r_q8 = nuwa_ag_hpf_sample(g, 1, sr_raw * 256);

        /* Interpolated power-guard gain */
        const uint64_t pg = prev_gain + (uint64_t)(((int64_t)(target_gain_q30 - prev_gain) * (int64_t)(i + 1u)) / (int64_t)frames);
        int64_t l = ((int64_t)(l_q8 >> 8) * (int64_t)pg) >> 30;
        int64_t r = ((int64_t)(r_q8 >> 8) * (int64_t)pg) >> 30;

        /* Accumulate post-HPF, pre-DRC power in Q30 of full-scale square (32768^2 = 2^30) */
        const int64_t pl = (l_q8 >> 8);
        const int64_t pr = (r_q8 >> 8);
        sum_sq[0] += (uint64_t)(pl * pl);
        sum_sq[1] += (uint64_t)(pr * pr);

        /* Stereo-linked -6 dBFS soft-knee DRC (2.5:1 ratio above NUWA_AG_DRC_THRESH) */
        const uint32_t al = (uint32_t)(l < 0 ? -l : l);
        const uint32_t ar = (uint32_t)(r < 0 ? -r : r);
        const uint32_t abs_max = al > ar ? al : ar;
        uint32_t drc_tgt_q16 = 65536u;
        if (abs_max > NUWA_AG_DRC_THRESH) {
            /* compressed = thresh + (abs_max - thresh) * 2 / 5 */
            const uint32_t comp = NUWA_AG_DRC_THRESH + ((abs_max - NUWA_AG_DRC_THRESH) * 2u) / 5u;
            drc_tgt_q16 = (uint32_t)(((uint64_t)comp << 16) / (uint64_t)abs_max);
        }
        if (drc_tgt_q16 < g->drc_env_q16) {
            /* Fast attack (~0.33 ms) */
            g->drc_env_q16 -= (g->drc_env_q16 - drc_tgt_q16) >> 4;
            if (g->drc_env_q16 < drc_tgt_q16) g->drc_env_q16 = drc_tgt_q16;
            g->limited_samples++;
        } else {
            /* Smooth release (~43 ms) */
            g->drc_env_q16 += (drc_tgt_q16 - g->drc_env_q16) >> 11;
        }
        l = (l * (int64_t)g->drc_env_q16) >> 16;
        r = (r * (int64_t)g->drc_env_q16) >> 16;

        /* Instant zero-clip peak limiter at -0.5 dBFS (30920) */
        const uint32_t pl_abs = (uint32_t)(l < 0 ? -l : l);
        const uint32_t pr_abs = (uint32_t)(r < 0 ? -r : r);
        const uint32_t post_max = pl_abs > pr_abs ? pl_abs : pr_abs;
        const uint32_t post_q16 = post_max << 16;
        if (post_q16 > g->peak_env_q16) {
            g->peak_env_q16 = post_q16;
        } else {
            g->peak_env_q16 -= g->peak_env_q16 >> NUWA_AG_PEAK_REL_SHIFT;
        }
        if (g->peak_env_q16 > (NUWA_AG_DRC_CEILING << 16)) {
            const uint64_t lim_q16 = ((uint64_t)NUWA_AG_DRC_CEILING << 16) / (uint64_t)(g->peak_env_q16 >> 16);
            l = (l * (int64_t)lim_q16) >> 16;
            r = (r * (int64_t)lim_q16) >> 16;
            g->limited_samples++;
        }

        /* Apply de-pop fade */
        if (fade_q15 != 32767u) {
            l = (l * (int64_t)fade_q15) >> 15;
            r = (r * (int64_t)fade_q15) >> 15;
        }

        /* Safety clamp (should never hit ceiling thanks to peak limiter) */
        if (l > 32767) { l = 32767; g->clipped_samples++; }
        else if (l < -32768) { l = -32768; g->clipped_samples++; }
        if (r > 32767) { r = 32767; g->clipped_samples++; }
        else if (r < -32768) { r = -32768; g->clipped_samples++; }

        pcm[2u * i]      = (int16_t)l;
        pcm[2u * i + 1u] = (int16_t)r;
    }

    /* Update 3-window exponential power averages (0.2s / 3s / 60s) */
    for (int c = 0; c < 2; ++c) {
        const uint64_t blk_avg = sum_sq[c] / (uint64_t)frames; /* already Q30 of 32768^2 */
        g->rms[c]  = g->rms[c]  + (int64_t)(((int64_t)(blk_avg - g->rms[c])  * (int64_t)frames) / (int64_t)NUWA_AG_RMS_FRAMES);
        g->fast[c] = g->fast[c] + (int64_t)(((int64_t)(blk_avg - g->fast[c]) * (int64_t)frames) / (int64_t)NUWA_AG_FAST_FRAMES);
        g->slow[c] = g->slow[c] + (int64_t)(((int64_t)(blk_avg - g->slow[c]) * (int64_t)frames) / (int64_t)NUWA_AG_SLOW_FRAMES);
    }

    g->power_gain_q30 = target_gain_q30;
    g->vol_cur_q15 = tv;

    if (g->swap_lr) {
        nuwa_audio_apply_spin(pcm, frames, 1u);
    }
}

#endif /* NUWA_AUDIO_GUARD_H */

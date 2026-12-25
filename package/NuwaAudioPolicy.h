/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C audio keepalive and headroom policy for nuwa (2x CS35L41 Halo DSP).
 * Shared between AudioProbe.cpp and host unit tests. */
#ifndef NUWA_AUDIO_POLICY_H
#define NUWA_AUDIO_POLICY_H

#include <stdint.h>

#define NUWA_AUDIO_KEEP_ALIVE_MS 30000u
/* Extra -1.64 dB (212/256) headroom on top of >> 16 (-6.02 dB) = -7.66 dB total at vol=100,
 * preventing CS35L41 Halo DSP boost clipping at max volume while preserving natural loudness. */
#define NUWA_AUDIO_HEADROOM_NUM  212u
#define NUWA_AUDIO_HEADROOM_DEN  256u

static inline int16_t nuwa_audio_scale_sample(int16_t sample, uint16_t q15)
{
    int32_t v = ((int32_t)sample * (int32_t)q15) >> 16;
    v = (v * (int32_t)NUWA_AUDIO_HEADROOM_NUM) / (int32_t)NUWA_AUDIO_HEADROOM_DEN;
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

/* Decide whether AudioProbe::serve() should transition from running -> stopOutput().
 * Never power down amps while output is wanted or unread tail frames remain in the ring. */
static inline int nuwa_audio_should_stop(
    int want_running,
    int is_running,
    uint64_t stop_asked_ms,
    uint64_t now_ms,
    uint32_t keep_ms,
    uint64_t pending_frames)
{
    if (!is_running || want_running || pending_frames > 0u) return 0;
    if (!stop_asked_ms) return 0;
    if (now_ms < stop_asked_ms) return 0;
    return (now_ms - stop_asked_ms) >= (uint64_t)keep_ms ? 1 : 0;
}

/* Decide whether cs35_halo_resume() needs to re-poke HALO_MBOX to wake CSPL.
 * Avoid resetting an already-active CSPL envelope on back-to-back lock/ringtone starts. */
static inline int nuwa_audio_halo_needs_mbox(uint32_t cspl_state)
{
    return (cspl_state == 0u) ? 1 : 0;
}

#endif /* NUWA_AUDIO_POLICY_H */

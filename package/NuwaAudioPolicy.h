/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C audio keepalive, volume, headroom, and IOA2 lock-sound cursor policy for nuwa.
 * Shared between AudioProbe.cpp and host unit tests. */
#ifndef NUWA_AUDIO_POLICY_H
#define NUWA_AUDIO_POLICY_H

#include <stdint.h>

#define NUWA_AUDIO_KEEP_ALIVE_MS 30000u
/* Slight -0.5 dB headroom when bypassed without DRC; when NuwaAudioGuard is active,
 * scaling is unity Q15 (>> 15) and peak/DRC/HPF protect the CS35L41 output cleanly. */
#define NUWA_AUDIO_HEADROOM_NUM  242u
#define NUWA_AUDIO_HEADROOM_DEN  256u

static inline int16_t nuwa_audio_scale_sample(int16_t sample, uint16_t q15)
{
    int32_t v = ((int32_t)sample * (int32_t)q15) >> 15;
    v = (v * (int32_t)NUWA_AUDIO_HEADROOM_NUM) / (int32_t)NUWA_AUDIO_HEADROOM_DEN;
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return (int16_t)v;
}

/* Decide initial read position in startOutput() without skipping short lock clicks.
 * Only advance past overwritten samples when cpos >= ring_frames. */
static inline uint64_t nuwa_audio_ioa2_start_pos(uint64_t cpos, uint32_t ring_frames, uint32_t period_frames)
{
    if (ring_frames == 0u || cpos < (uint64_t)ring_frames) return 0u;
    const uint64_t keep = ring_frames > period_frames ? (uint64_t)(ring_frames - period_frames) : 0u;
    return cpos - keep;
}

/* Plan next read position & frame count from IOA2 ring.
 * Never drops short UI/lock sounds on cpos > (ring - period); only resyncs on true wrap (>= ring_frames). */
static inline uint32_t nuwa_audio_ioa2_plan_read(
    uint64_t cpos,
    uint64_t *pos_io,
    int epoch_changed,
    int spk_running,
    uint32_t ring_frames,
    uint32_t period_frames)
{
    if (!pos_io || ring_frames == 0u || period_frames == 0u) return 0u;
    uint64_t pos = epoch_changed ? 0u : *pos_io;
    if (cpos < pos) {
        pos = nuwa_audio_ioa2_start_pos(cpos, ring_frames, period_frames);
    } else if ((cpos - pos) >= (uint64_t)ring_frames) {
        const uint64_t keep = ring_frames > period_frames ? (uint64_t)(ring_frames - period_frames) : 0u;
        pos = cpos - keep;
    }
    *pos_io = pos;
    const uint64_t avail = cpos > pos ? (cpos - pos) : 0u;
    if (avail >= (uint64_t)period_frames) return period_frames;
    if (!spk_running && avail > 0u) return (uint32_t)avail;
    return 0u;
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

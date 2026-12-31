/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 Samsung E6 EM-cycle 16-pulse / 3-pulse 2 s debounce helper (#60 M6).
 * Ported from pubglite55-UniXNU-nuwa/package/NuwaBacklightMath.h (BSD-2-Clause-Patent).
 * Keeps auto-brightness jitter near ~80 nits (DBV 325..336) from repeatedly sending
 * the 12-command EM-cycle DCS sequence while holding the DSI lock. */
#ifndef NUWA_EM_CYCLE_DEBOUNCE_H
#define NUWA_EM_CYCLE_DEBOUNCE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_EM16_PEAK_DBV_THRESHOLD  328u
#define NUWA_EM16_PULSE_ENTER_DBV     325u
#define NUWA_EM16_PULSE_EXIT_DBV      336u
#define NUWA_EM16_MIN_DWELL_MS        2000u
#define NUWA_EM16_HOLD_ABOVE_ENTER    332u  /* > 325, untouched by sanitizePanelDbv() */
#define NUWA_EM16_HOLD_BELOW_EXIT     335u  /* < 336, untouched by sanitizePanelDbv() */

static inline uint32_t nuwa_em16_mirror_sanitize_dbv(uint32_t level)
{
    if (level >= 326u && level <= 328u) return 325u;
    if (level >= 329u && level <= 331u) return 332u;
    return level;
}

/* shadow: -1 unknown, 0 = 3-pulse, 1 = 16-pulse. */
static inline int nuwa_em16_shadow_after_send(int shadow, uint32_t sent_target)
{
    if (sent_target == 0u) return shadow;
    const uint32_t level = nuwa_em16_mirror_sanitize_dbv(sent_target);
    if (shadow < 0) return level <= NUWA_EM16_PEAK_DBV_THRESHOLD ? 1 : 0;
    if (shadow != 0) return level < NUWA_EM16_PULSE_EXIT_DBV ? 1 : 0;
    return level <= NUWA_EM16_PULSE_ENTER_DBV ? 1 : 0;
}

/* Hold target on the current side of the EM-cycle boundary during the 2 s dwell window. */
static inline uint32_t nuwa_em16_debounced_target(uint32_t target, int shadow,
                                                  uint64_t now_ms, uint64_t dwell_until_ms)
{
    if (shadow < 0 || target == 0u || now_ms >= dwell_until_ms) return target;
    const uint32_t level = nuwa_em16_mirror_sanitize_dbv(target);
    if (shadow == 0 && level <= NUWA_EM16_PULSE_ENTER_DBV) return NUWA_EM16_HOLD_ABOVE_ENTER;
    if (shadow != 0 && level >= NUWA_EM16_PULSE_EXIT_DBV) return NUWA_EM16_HOLD_BELOW_EXIT;
    return target;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_EM_CYCLE_DEBOUNCE_H */

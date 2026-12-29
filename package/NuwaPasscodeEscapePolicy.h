/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NuwaPasscodeEscapePolicy.h — Pure C11 safety policy for Wave 4 (#21).
 *
 * SAFETY P0 INVARIANTS (MUST be verified before any passcode persistence is enabled):
 *   1. Either `nopin=1` or `passcode-reset=1` boot-arg triggers full emergency wipe.
 *   2. Never trigger device obliteration/wipe or permanent lockout.
 *   3. Backoff delay is strictly capped (<= 900 s).
 */
#ifndef NUWA_PASSCODE_ESCAPE_POLICY_H
#define NUWA_PASSCODE_ESCAPE_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_PASSCODE_ESCAPE_PATH_COUNT 4u

static inline const char *nuwa_passcode_escape_path(unsigned idx) {
    switch (idx) {
    case 0u: return "/private/var/.unixnu-aks-keybag-v1";
    case 1u: return "/private/var/keybags/systembag.kb";
    case 2u: return "/private/var/mobile/Library/Preferences/com.nuwa.passcode.plist";
    case 3u: return "/private/var/mobile/Library/Preferences/com.nuwa.faceunlock.plist";
    default: return (const char *)0;
    }
}

static inline int nuwa_passcode_escape_requested(int nopin_arg, int reset_arg) {
    return (nopin_arg == 1 || reset_arg == 1) ? 1 : 0;
}

/* Hard-disable permanent lockout / wipe: max backoff capped at 900s (15 min). */
static inline uint32_t nuwa_passcode_backoff_sec(uint32_t failed_attempts) {
    if (failed_attempts <= 4u) return 0u;
    if (failed_attempts == 5u) return 60u;
    if (failed_attempts == 6u) return 300u;
    return 900u;
}

static inline int nuwa_passcode_should_wipe(uint32_t failed_attempts) {
    (void)failed_attempts;
    return 0; /* Hard safety invariant: NEVER obliterate persistent Data volume. */
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_PASSCODE_ESCAPE_POLICY_H */

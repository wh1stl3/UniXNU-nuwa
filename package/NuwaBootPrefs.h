/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Boot-time userland preference (.plist) writer for nuwa.
 * Runs in stage 4 after /private/var is mounted writable and before initproc exec,
 * kept separate from package/nuwa-watchdog/ (which owns only launchd disabled.plist).
 */
#ifndef _NUWA_BOOT_PREFS_H_
#define _NUWA_BOOT_PREFS_H_

#include <sys/types.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct proc;

/* Diagnostic bitmask:
 *   bits 0..7:  number of plist files successfully written
 *   bits 8..15: number of plist writes skipped (already present or read-only)
 *   bits 16..23: number of plist write errors
 */
extern volatile uint32_t nuwa_boot_prefs_diag;

void nuwa_boot_prefs_apply(struct proc *p, user_addr_t scratch, int data_readonly);

#ifdef __cplusplus
}
#endif

#endif /* _NUWA_BOOT_PREFS_H_ */

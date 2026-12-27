/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host-testable safe delayed LaunchServices persistence policy for nuwa (iOS 18.6.2 22G100).
 *
 * Background: writing the persistence marker before lsd registers and flushes all 50+ staged
 * system apps traps a partial .csstore across reboots (Settings/Phone only).
 * This policy only allows skipping native_ls_store_drop() when BOTH:
 *   1) the post-boot delayed marker (/private/var/ngpu/ls-store-ready-v3) exists, AND
 *   2) the on-disk com.apple.LaunchServices-*.csstore size >= min_full_bytes, AND
 *   3) emergency override boot-arg nuwa-ls-drop=1 is NOT set.
 */
#ifndef NUWA_LS_PERSIST_POLICY_H
#define NUWA_LS_PERSIST_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_LS_READY_MARKER "/private/var/ngpu/ls-store-ready-v3"
#define NUWA_LS_MIN_STAGED_APPS 38u
#define NUWA_LS_DEFAULT_MIN_CSSTORE_BYTES (6144ULL * 1024ULL) /* 6 MiB (22G100 full store ~9.3 MiB) */
#define NUWA_LS_STABLE_CHECKS_REQUIRED 2u

static inline bool nuwa_ls_should_keep_store(bool force_drop,
                                             bool marker_exists,
                                             uint64_t csstore_size_bytes,
                                             uint64_t min_full_bytes) {
  if (force_drop || !marker_exists) return false;
  if (min_full_bytes == 0ULL) min_full_bytes = NUWA_LS_DEFAULT_MIN_CSSTORE_BYTES;
  return csstore_size_bytes >= min_full_bytes;
}

static inline bool nuwa_ls_ready_to_commit(uint32_t staged_apps_count,
                                           uint64_t csstore_size_bytes,
                                           uint64_t prev_csstore_size_bytes,
                                           uint32_t stable_checks,
                                           uint64_t min_full_bytes) {
  if (min_full_bytes == 0ULL) min_full_bytes = NUWA_LS_DEFAULT_MIN_CSSTORE_BYTES;
  if (staged_apps_count < NUWA_LS_MIN_STAGED_APPS) return false;
  if (csstore_size_bytes < min_full_bytes) return false;
  if (csstore_size_bytes != prev_csstore_size_bytes) return false;
  return stable_checks >= NUWA_LS_STABLE_CHECKS_REQUIRED;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_LS_PERSIST_POLICY_H */

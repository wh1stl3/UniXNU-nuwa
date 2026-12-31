/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure C11 policy helpers for nuwa 4K/16K Jetsam daemon protection and settle (#60 D1). */
#ifndef NUWA_JETSAM_POLICY_H
#define NUWA_JETSAM_POLICY_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline bool nuwa_jetsam_policy_is_protected(int protect_enabled, int32_t eff_priority, const char *comm)
{
    if (!protect_enabled) {
        return false;
    }
    if (eff_priority >= 140) {
        return true;
    }
    if (!comm || comm[0] == '\0') {
        return false;
    }
    return (strcmp(comm, "amfid") == 0 ||
            strcmp(comm, "backboardd") == 0 ||
            strcmp(comm, "SpringBoard") == 0 ||
            strcmp(comm, "WindowServer") == 0 ||
            strcmp(comm, "runningboardd") == 0 ||
            strcmp(comm, "trustd") == 0 ||
            strcmp(comm, "securityd") == 0 ||
            strcmp(comm, "containermanagerd") == 0 ||
            strcmp(comm, "lsd") == 0 ||
            strcmp(comm, "mediaserverd") == 0 ||
            strcmp(comm, "launchservicesd") == 0 ||
            strcmp(comm, "installd") == 0);
}

static inline int nuwa_jetsam_settle_clamp_ms(int max_ms)
{
    if (max_ms < 0) return 0;
    if (max_ms > 2000) return 2000;
    return max_ms;
}

static inline int nuwa_jetsam_settle_clamp_step_ms(int step_ms)
{
    if (step_ms <= 0 || step_ms > 250) return 25;
    return step_ms;
}

static inline int nuwa_jetsam_settle_wait_ms(
    int enable,
    int32_t priority,
    int32_t fg_pri,
    int32_t max_pri,
    int max_ms,
    int step_ms,
    bool (*is_healthy)(void *ctx),
    void *ctx)
{
    if (!enable || max_pri <= 0 || !is_healthy) {
        return 0;
    }
    if (priority < fg_pri || priority >= max_pri) {
        return 0;
    }
    const int cap = nuwa_jetsam_settle_clamp_ms(max_ms);
    const int step = nuwa_jetsam_settle_clamp_step_ms(step_ms);
    int waited = 0;
    while (!is_healthy(ctx)) {
        if (waited >= cap) {
            break;
        }
        waited += step;
        if (waited < 0) {
            break;
        }
    }
    return waited;
}

#endif /* NUWA_JETSAM_POLICY_H */

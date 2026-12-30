/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C11 scan generation state machine for WifiNet.cpp (#44 / #52 item 5).
 * Isolates 20 ms / 350 ms cached scan completions from real in-flight HW scans
 * so a stale cached callback can NEVER clear gScanning or post kEvScanDone
 * while a hardware scan is active. */
#ifndef NUWA_WIFI_SCAN_GEN_H
#define NUWA_WIFI_SCAN_GEN_H

#include <stdint.h>
#include "WifiScanPolicy.h"

struct nuwa_wifi_scan_gen {
    uint32_t active_gen;
    uint32_t hw_active;
    uint32_t scanning;
    uint32_t cached_gen;
    uint32_t cached_pending;
    uint32_t stale_ignored;
    uint32_t bg_throttled;
};

static inline int nuwa_wifi_scan_gen_start_cached(
    struct nuwa_wifi_scan_gen *st,
    uint32_t *gen_out)
{
    if (!st || !gen_out) return 0;
    if (st->hw_active) return 0;
    st->active_gen++;
    st->scanning = 1u;
    st->cached_gen = st->active_gen;
    st->cached_pending = 1u;
    *gen_out = st->active_gen;
    return 1;
}

static inline int nuwa_wifi_scan_gen_start_hw(
    struct nuwa_wifi_scan_gen *st,
    uint32_t *gen_out)
{
    if (!st || !gen_out) return 0;
    st->active_gen++;
    st->hw_active = 1u;
    st->scanning = 1u;
    st->cached_pending = 0u;
    *gen_out = st->active_gen;
    return 1;
}

static inline int nuwa_wifi_scan_gen_finish_cached(
    struct nuwa_wifi_scan_gen *st,
    uint32_t gen)
{
    if (!st) return 0;
    if (st->hw_active || !st->cached_pending || gen != st->active_gen) {
        st->stale_ignored++;
        return 0;
    }
    st->cached_pending = 0u;
    st->scanning = 0u;
    return 1;
}

static inline int nuwa_wifi_scan_gen_finish_hw(struct nuwa_wifi_scan_gen *st)
{
    if (!st) return 0;
    st->hw_active = 0u;
    st->cached_pending = 0u;
    st->scanning = 0u;
    return 1;
}

static inline void nuwa_wifi_scan_gen_hw_failed(struct nuwa_wifi_scan_gen *st)
{
    if (!st) return;
    st->hw_active = 0u;
    st->scanning = 0u;
}

static inline void nuwa_wifi_scan_gen_power_off(struct nuwa_wifi_scan_gen *st)
{
    if (!st) return;
    st->active_gen++;
    st->hw_active = 0u;
    st->cached_pending = 0u;
    st->scanning = 0u;
}

static inline int nuwa_wifi_scan_is_data_throttled(
    enum sheng_wifi_link link,
    uint64_t link_ms,
    int held,
    uint64_t now_ms,
    uint64_t last_data_ms)
{
    if (link != ShengWifiLinkUp || !held) return 0;
    if (link_ms < SHENG_WIFI_LINK_SETTLE_MS) return 0;
    return sheng_wifi_data_active(last_data_ms, now_ms) ? 1 : 0;
}

#endif /* NUWA_WIFI_SCAN_GEN_H */

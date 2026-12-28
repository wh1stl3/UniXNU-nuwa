/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Change-driven powerd notification policy for ShengBattery (nuwa).
 * Pure C, zero kernel dependencies, host-testable. */
#ifndef NUWA_BATTERY_POLICY_H
#define NUWA_BATTERY_POLICY_H

#include <stdint.h>
#include <string.h>
#include "ShengBattmgr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_BAT_NOTIFY_MV_DELTA    50
#define NUWA_BAT_NOTIFY_ADAPT_MV    500
#define NUWA_BAT_NOTIFY_TEMP_DELTA  100 /* 1.00 C (hundredths) */
#define NUWA_BAT_AWAKE_HEARTBEAT_MS 300000u

struct nuwa_battery_notify_state {
    uint8_t valid;
    int present;
    int external_known;
    int external;
    int status_known;
    int charging;
    int fully_charged;
    int critical;
    int charge_inhibited;
    int percent;
    int voltage_mv;
    int temperature_valid;
    int temperature;
    uint32_t adapter_family;
    int adapter_watts;
    int adapter_mv;
    uint64_t last_notify_ms;
    uint32_t notified;
    uint32_t suppressed;
};

static inline void nuwa_battery_notify_init(struct nuwa_battery_notify_state *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

static inline int nuwa_bat_abs_diff(int a, int b) {
    const int64_t d = (int64_t)a - (int64_t)b;
    return (int)(d < 0 ? -d : d);
}

static inline int nuwa_battery_should_notify(struct nuwa_battery_notify_state *st,
                                             const ShengBatterySnapshot *s,
                                             int awake, uint64_t now_ms) {
    if (!st || !s) return 1;
    int notify = 0;
    if (!st->valid) {
        notify = 1;
    } else if (s->present != st->present ||
               s->external_known != st->external_known ||
               s->external != st->external ||
               s->status_known != st->status_known ||
               s->charging != st->charging ||
               s->fully_charged != st->fully_charged ||
               s->critical != st->critical ||
               s->charge_inhibited != st->charge_inhibited) {
        notify = 1;
    } else if (s->adapter_family != st->adapter_family ||
               s->adapter_watts != st->adapter_watts ||
               nuwa_bat_abs_diff(s->adapter_mv, st->adapter_mv) >= NUWA_BAT_NOTIFY_ADAPT_MV) {
        notify = 1;
    } else if (s->percent != st->percent ||
               nuwa_bat_abs_diff(s->voltage_mv, st->voltage_mv) >= NUWA_BAT_NOTIFY_MV_DELTA ||
               s->temperature_valid != st->temperature_valid ||
               (s->temperature_valid && nuwa_bat_abs_diff(s->temperature, st->temperature) >= NUWA_BAT_NOTIFY_TEMP_DELTA) ||
               (s->percent <= 5) ||
               (s->voltage_mv > 0 && s->voltage_mv <= 3400)) {
        notify = 1;
    } else if (awake && now_ms >= st->last_notify_ms &&
               (now_ms - st->last_notify_ms) >= NUWA_BAT_AWAKE_HEARTBEAT_MS) {
        notify = 1;
    }

    if (notify) {
        st->valid = 1u;
        st->present = s->present;
        st->external_known = s->external_known;
        st->external = s->external;
        st->status_known = s->status_known;
        st->charging = s->charging;
        st->fully_charged = s->fully_charged;
        st->critical = s->critical;
        st->charge_inhibited = s->charge_inhibited;
        st->percent = s->percent;
        st->voltage_mv = s->voltage_mv;
        st->temperature_valid = s->temperature_valid;
        st->temperature = s->temperature;
        st->adapter_family = s->adapter_family;
        st->adapter_watts = s->adapter_watts;
        st->adapter_mv = s->adapter_mv;
        st->last_notify_ms = now_ms;
        ++st->notified;
    } else {
        ++st->suppressed;
    }
    return notify;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_BATTERY_POLICY_H */

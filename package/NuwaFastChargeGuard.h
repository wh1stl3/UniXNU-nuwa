/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C safety guard for Xiaomi 13 Pro (nuwa, SM8550 / PM8550B) PD/PPS & MiPPS fast charging.
 * Units: temp_c_x100 (0.01 C), vbus_mv / vbat_mv (mV), ibus_ma / ibat_ma (mA).
 * Host-testable with zero kernel dependencies. */
#ifndef NUWA_FAST_CHARGE_GUARD_H
#define NUWA_FAST_CHARGE_GUARD_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

enum NuwaFcState {
    kFcNormal = 0,
    kFcThermWarn42C = 1,
    kFcThermCrit45C = 2,
    kFcThermCutoff48C = 3,
    kFcOvpLockout = 4,
    kFcOcpFoldback = 5,
    kFcTempInvalidSafe = 6
};

struct NuwaFcInput {
    int external;
    int pd_active;
    int temp_valid;
    int32_t temp_c_x100;
    int32_t vbus_mv;
    int32_t vbat_mv;
    int32_t ibus_ma;
    int32_t ibat_ma;
};

struct NuwaFcAction {
    int state;
    int allow_hv_auth;
    int revoke_pd_verified;
    int suspend_input;
    int target_icl_ua; /* 0 = no override, >0 = USB_SET ICL limit in uA */
    int therm_level;   /* 0 = normal, >0 = throttle level */
};

struct NuwaFcGuard {
    int state;
    uint8_t hv_lockout;
    uint8_t cool_ticks;
    int32_t ocp_icl_ma;
};

static inline void nuwa_fc_guard_init(struct NuwaFcGuard *g) {
    if (g) memset(g, 0, sizeof(*g));
}

static inline void nuwa_fc_guard_step(
    struct NuwaFcGuard *g,
    const struct NuwaFcInput *in,
    struct NuwaFcAction *out)
{
    memset(out, 0, sizeof(*out));
    if (!g || !in) return;

    if (!in->external) {
        nuwa_fc_guard_init(g);
        out->state = kFcNormal;
        return;
    }

    /* Hardware OVP check (latched for this cable attachment). */
    const int vbus_ovp = (in->vbus_mv > 21500) || (!in->pd_active && in->vbus_mv > 10500);
    const int vbat_ovp = (in->vbat_mv > 4550);
    if (vbus_ovp || vbat_ovp || g->hv_lockout) {
        g->hv_lockout = 1u;
        g->state = kFcOvpLockout;
        out->state = kFcOvpLockout;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->suspend_input = (in->vbat_mv > 4580) ? 1 : 0;
        out->target_icl_ua = 1000000; /* 5V / 1.0A safe fallback */
        out->therm_level = 6;
        return;
    }

    /* Fail-safe: invalid temperature disables HV charging. */
    if (!in->temp_valid) {
        g->state = kFcTempInvalidSafe;
        g->cool_ticks = 0u;
        out->state = kFcTempInvalidSafe;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->target_icl_ua = 1500000;
        out->therm_level = 4;
        return;
    }

    /* Thermal cutoff >= 48.0 C (resume <= 43.0 C). */
    if (in->temp_c_x100 >= 4800 || (g->state == kFcThermCutoff48C && in->temp_c_x100 > 4300)) {
        g->state = kFcThermCutoff48C;
        g->cool_ticks = 0u;
        out->state = kFcThermCutoff48C;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->suspend_input = 1;
        out->target_icl_ua = 1500000;
        out->therm_level = 8;
        return;
    }

    /* Critical thermal >= 45.0 C: revoke MiPPS, lock 5V/1.5A BC1.2/PD baseline. */
    if (in->temp_c_x100 >= 4500 || (g->state == kFcThermCrit45C && in->temp_c_x100 > 4100)) {
        g->state = kFcThermCrit45C;
        g->cool_ticks = 0u;
        out->state = kFcThermCrit45C;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->target_icl_ua = 1500000;
        out->therm_level = 6;
        return;
    }

    /* OCP check: fold back -500 mA per tick down to 1500 mA baseline. */
    const int warn_band = (in->temp_c_x100 >= 4200 || g->state == kFcThermWarn42C);
    const int ocp = (in->ibus_ma > 6500) || (in->ibat_ma > 13000) || (warn_band && in->ibat_ma > 4000);
    if (ocp) {
        if (g->ocp_icl_ma <= 0) g->ocp_icl_ma = 3000;
        if (g->ocp_icl_ma > 1500) g->ocp_icl_ma -= 500;
        if (g->ocp_icl_ma < 1500) g->ocp_icl_ma = 1500;
        g->state = kFcOcpFoldback;
        g->cool_ticks = 0u;
        out->state = kFcOcpFoldback;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->target_icl_ua = g->ocp_icl_ma * 1000;
        out->therm_level = 4;
        return;
    }
    g->ocp_icl_ma = 0;

    /* Warning thermal >= 42.0 C (hysteresis unlock: 3 consecutive ticks <= 39.5 C). */
    if (in->temp_c_x100 >= 4200) {
        g->state = kFcThermWarn42C;
        g->cool_ticks = 0u;
        out->state = kFcThermWarn42C;
        out->allow_hv_auth = 0;
        out->revoke_pd_verified = 1;
        out->target_icl_ua = 2000000; /* <= 18W standard 9V/2A PD */
        out->therm_level = 3;
        return;
    }
    if (g->state == kFcThermWarn42C) {
        if (in->temp_c_x100 <= 3950) {
            if (++g->cool_ticks >= 3u) {
                g->state = kFcNormal;
                g->cool_ticks = 0u;
            }
        } else {
            g->cool_ticks = 0u;
        }
        if (g->state == kFcThermWarn42C) {
            out->state = kFcThermWarn42C;
            out->allow_hv_auth = 0;
            out->revoke_pd_verified = 1;
            out->target_icl_ua = 2000000;
            out->therm_level = 3;
            return;
        }
    }

    g->state = kFcNormal;
    g->cool_ticks = 0u;
    out->state = kFcNormal;
    out->allow_hv_auth = in->pd_active ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* NUWA_FAST_CHARGE_GUARD_H */

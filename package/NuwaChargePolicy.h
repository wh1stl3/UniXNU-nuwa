/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C bypass charging & charge-limit state machine for nuwa (SM8550).
 * Hardware truth from nuwa OS4.0.2.0 qti_battery_charger.ko:
 *   - XM_PROP_SMART_CHG (0x70): hardware bypass charge limit (60..95%)
 *   - XM_PROP_CHARGING_SUSPEND_BATTERY (0xdc): suspend battery charging while USBIN powers VSYS
 *   - XM_PROP_INPUT_SUSPEND (0x2a): NEVER written (cuts USBIN and drains battery)
 *   - Hard redline: NEVER bypass/suspend battery charging when SOC < 25% or unknown.
 * Zero floating point, zero kernel deps, host-testable (ASan+UBSan). */
#ifndef NUWA_CHARGE_POLICY_H
#define NUWA_CHARGE_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NUWA_BYPASS_MODE_OFF       0u
#define NUWA_BYPASS_MODE_MANUAL    1u
#define NUWA_BYPASS_MODE_AUTO_GAME 2u

#define NUWA_BYPASS_FLOOR_MIN      25u /* Hard safety floor aligned with context-brief.md */
#define NUWA_BYPASS_FLOOR_DEFAULT  30u
#define NUWA_BYPASS_HYST_PCT       2u
#define NUWA_SMART_CHG_MIN_SOC     60u
#define NUWA_SMART_CHG_MAX_SOC     95u

#define NUWA_CHG_ENTER_TICKS       2u
#define NUWA_CHG_EXIT_TICKS        3u

enum {
    NuwaBypassReasonNone = 0,
    NuwaBypassReasonManual = 1,
    NuwaBypassReasonAutoGame = 2,
    NuwaBypassReasonLimit = 3,
    NuwaBypassReasonLowSoc = 4,
    NuwaBypassReasonUnplugged = 5,
    NuwaBypassReasonScreenOff = 6,
    NuwaBypassReasonLowPower = 7,
    NuwaBypassReasonOff = 8
};

typedef struct {
    uint32_t bypass_mode;   /* 0=off, 1=manual, 2=auto_game */
    uint32_t limit_soc;     /* 0=off, else 60..95 */
    uint32_t bypass_floor;  /* >= 25 (default 30) */
} NuwaChargePolicyConfig;

typedef struct {
    int usb_online;
    int soc_pct;            /* < 0 means unknown */
    int panel_dark;
    int vbus_mv;
    int adapter_watts;
    int usb_max_ma;
    int port_type;          /* 1 = SDP */
    int gpu_busy_pct;       /* 0..100 */
    int max_soc_mc;         /* millidegrees C */
    int batt_temp_x100;     /* hundredths of C */
} NuwaChargePolicyInput;

typedef struct {
    uint8_t bypass_active;
    uint8_t enter_streak;
    uint8_t exit_streak;
    uint8_t last_reason;
    uint32_t entries;
    uint32_t exits;
} NuwaChargePolicyState;

typedef struct {
    uint32_t want_smart_chg_limit; /* 0 = disable 0x70, else 60..95 */
    uint8_t  want_batt_suspend;    /* 0 = charge allowed, 1 = write 0xdc=1 */
    uint8_t  bypass_active;
    uint8_t  reason;
} NuwaChargePolicyAction;

static inline uint32_t nuwa_chg_clamp_floor(uint32_t floor)
{
    if (floor < NUWA_BYPASS_FLOOR_MIN) return NUWA_BYPASS_FLOOR_MIN;
    if (floor > NUWA_SMART_CHG_MAX_SOC) return NUWA_SMART_CHG_MAX_SOC;
    return floor;
}

static inline uint32_t nuwa_chg_clamp_limit(uint32_t lim)
{
    if (lim == 0u) return 0u;
    if (lim < NUWA_SMART_CHG_MIN_SOC) return NUWA_SMART_CHG_MIN_SOC;
    if (lim > NUWA_SMART_CHG_MAX_SOC) return NUWA_SMART_CHG_MAX_SOC;
    return lim;
}

static inline void nuwa_chg_policy_init(NuwaChargePolicyState *st, NuwaChargePolicyConfig *cfg)
{
    if (st) {
        st->bypass_active = 0u;
        st->enter_streak = 0u;
        st->exit_streak = 0u;
        st->last_reason = NuwaBypassReasonOff;
        st->entries = 0u;
        st->exits = 0u;
    }
    if (cfg) {
        cfg->bypass_mode = NUWA_BYPASS_MODE_AUTO_GAME;
        cfg->limit_soc = 0u;
        cfg->bypass_floor = NUWA_BYPASS_FLOOR_DEFAULT;
    }
}

static inline int nuwa_chg_power_adequate(const NuwaChargePolicyInput *in)
{
    if (!in || !in->usb_online) return 0;
    if (in->vbus_mv >= 7000 || in->adapter_watts >= 10) return 1;
    if (in->usb_max_ma >= 2000 && in->port_type != 1) return 1;
    return 0;
}

static inline void nuwa_chg_policy_step(
    const NuwaChargePolicyConfig *cfg,
    NuwaChargePolicyState *st,
    const NuwaChargePolicyInput *in,
    NuwaChargePolicyAction *out)
{
    out->want_smart_chg_limit = 0u;
    out->want_batt_suspend = 0u;
    out->bypass_active = 0u;
    out->reason = NuwaBypassReasonOff;
    if (!cfg || !st || !in) return;

    const uint32_t floor = nuwa_chg_clamp_floor(cfg->bypass_floor);
    const uint32_t exit_soc = floor > (NUWA_BYPASS_FLOOR_MIN + NUWA_BYPASS_HYST_PCT)
                                  ? (floor - NUWA_BYPASS_HYST_PCT)
                                  : NUWA_BYPASS_FLOOR_MIN;
    const uint32_t limit = nuwa_chg_clamp_limit(cfg->limit_soc);

    /* Charge limit (0x70 smart_chg) operates independently across screen states,
     * but never disables charging below the hard 25% redline. */
    if (limit > 0u && in->soc_pct >= (int)NUWA_BYPASS_FLOOR_MIN) {
        out->want_smart_chg_limit = limit;
    }

    const uint8_t was_active = st->bypass_active;
    uint8_t want_bypass = 0u;
    uint8_t reason = NuwaBypassReasonOff;

    if (!in->usb_online) {
        st->enter_streak = st->exit_streak = 0u;
        reason = NuwaBypassReasonUnplugged;
    } else if (in->soc_pct < (int)NUWA_BYPASS_FLOOR_MIN) {
        /* Hard safety redline: unknown (<0) or <25% SOC NEVER bypasses. */
        st->enter_streak = st->exit_streak = 0u;
        reason = NuwaBypassReasonLowSoc;
    } else if (cfg->bypass_mode == NUWA_BYPASS_MODE_OFF) {
        st->enter_streak = st->exit_streak = 0u;
        reason = NuwaBypassReasonOff;
    } else if (cfg->bypass_mode == NUWA_BYPASS_MODE_MANUAL) {
        st->exit_streak = 0u;
        if (was_active ? (in->soc_pct > (int)exit_soc) : (in->soc_pct >= (int)floor)) {
            want_bypass = 1u;
            reason = NuwaBypassReasonManual;
        } else {
            st->enter_streak = 0u;
            reason = NuwaBypassReasonLowSoc;
        }
    } else {
        /* NUWA_BYPASS_MODE_AUTO_GAME */
        if (in->panel_dark) {
            st->enter_streak = st->exit_streak = 0u;
            reason = NuwaBypassReasonScreenOff;
        } else if (!nuwa_chg_power_adequate(in)) {
            st->enter_streak = st->exit_streak = 0u;
            reason = NuwaBypassReasonLowPower;
        } else if (was_active ? (in->soc_pct <= (int)exit_soc) : (in->soc_pct < (int)floor)) {
            st->enter_streak = st->exit_streak = 0u;
            reason = NuwaBypassReasonLowSoc;
        } else {
            const int hot_or_busy = (in->gpu_busy_pct >= 35 ||
                                     in->max_soc_mc >= 78000 ||
                                     in->batt_temp_x100 >= 4000);
            const int cool_and_idle = (in->gpu_busy_pct < 15 &&
                                       in->max_soc_mc < 70000 &&
                                       in->batt_temp_x100 <= 3600);
            if (!was_active) {
                st->exit_streak = 0u;
                if (hot_or_busy) {
                    if (++st->enter_streak >= NUWA_CHG_ENTER_TICKS) {
                        st->enter_streak = 0u;
                        want_bypass = 1u;
                        reason = NuwaBypassReasonAutoGame;
                    }
                } else {
                    st->enter_streak = 0u;
                }
            } else {
                st->enter_streak = 0u;
                if (cool_and_idle) {
                    if (++st->exit_streak >= NUWA_CHG_EXIT_TICKS) {
                        st->exit_streak = 0u;
                        want_bypass = 0u;
                        reason = NuwaBypassReasonOff;
                    } else {
                        want_bypass = 1u;
                        reason = NuwaBypassReasonAutoGame;
                    }
                } else {
                    st->exit_streak = 0u;
                    want_bypass = 1u;
                    reason = NuwaBypassReasonAutoGame;
                }
            }
        }
    }

    if (want_bypass && !was_active) st->entries++;
    if (!want_bypass && was_active) st->exits++;
    st->bypass_active = want_bypass;
    st->last_reason = reason;

    out->bypass_active = want_bypass;
    out->reason = reason;

    /* Map desired bypass state onto complementary SM8550 actuators:
     *   - SOC >= 60%: prefer hardware XM_PROP_SMART_CHG (0x70)
     *   - 25% <= SOC < 60%: use XM_PROP_CHARGING_SUSPEND_BATTERY (0xdc) */
    if (want_bypass) {
        if (in->soc_pct >= (int)NUWA_SMART_CHG_MIN_SOC) {
            const uint32_t eff = (limit > 0u && limit < NUWA_SMART_CHG_MIN_SOC) ? limit : NUWA_SMART_CHG_MIN_SOC;
            out->want_smart_chg_limit = eff;
            out->want_batt_suspend = 0u;
        } else {
            out->want_batt_suspend = 1u;
        }
    } else if (out->want_smart_chg_limit > 0u && in->usb_online &&
               in->soc_pct >= (int)out->want_smart_chg_limit) {
        out->reason = NuwaBypassReasonLimit;
    }
}

#ifdef __cplusplus
}
#endif
#endif /* NUWA_CHARGE_POLICY_H */

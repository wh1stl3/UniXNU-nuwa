/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The battery manager the audio DSP runs (PMIC GLINK, channel "PMIC_RTR_ADSP_APPS"): messages start with a 12-byte header (owner, type,
 * opcode); a property read is a request {battery 0, property, 0} answered by {property, value, result}; the DSP also sends notifications
 * when something changed. This is the message codec, the refresh cycle (one request in flight, the next one only when it is answered
 * or the owner's timer gives up on it) and the mapping to what iOS reads from a power source. No I/O, no waits: the owner sends the
 * bytes and feeds back what arrives. Charging itself stays with the DSP firmware; settings written here are keyboard attachment and the USB input current
 * limit on a computer's port, which the firmware keeps low until the host side asks for more (as a USB device stack does once the
 * port configured it). */
#ifndef SHENG_BATTMGR_H
#define SHENG_BATTMGR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define SHENG_BATTMGR_OWNER 32778u  /* the battery manager; 32779 is the USB-C port manager on the same channel */
#define SHENG_BATTMGR_TYPE_REQUEST 1u
#define SHENG_BATTMGR_TYPE_NOTIFY 2u
#define SHENG_BATTMGR_OP_REQUEST_NOTIFICATION 0x04u
#define SHENG_BATTMGR_OP_NOTIFICATION 0x07u
#define SHENG_BATTMGR_OP_BATTERY_GET 0x30u
#define SHENG_BATTMGR_OP_BATTERY_SET 0x31u
#define SHENG_BATTMGR_OP_USB_GET 0x32u
#define SHENG_BATTMGR_OP_USB_SET 0x33u
#define SHENG_BATTMGR_OP_BOARD_GET 0x50u  /* the board's own properties, same request and answer shape: fuel gauges, charger state */
#define SHENG_BATTMGR_OP_BOARD_SET 0x51u
#define SHENG_BATTMGR_XM_MTBF_CURRENT 0x62u  /* 98 (0x62): nuwa OS4.0.2.0 SM8550 Xiaomi XM_PROP_MTBF_CURRENT (mA), +1 offset vs LineageOS 22.2 */
#define SHENG_BATTMGR_SMART_CHG 0x70u  /* 112 (0x70): nuwa OS4.0.2.0 SM8550 XM_PROP_SMART_CHG (hardware bypass limit) */
#define SHENG_BATTMGR_CHG_SUSPEND_BATT 0xdcu /* 220 (0xdc): nuwa OS4.0.2.0 XM_PROP_CHARGING_SUSPEND_BATTERY */
#define SHENG_SMART_CHG_NAV_ENABLE     0x03u
#define SHENG_SMART_CHG_NAV_DISABLE    0x02u
#define SHENG_SMART_CHG_GLOBAL_ENABLE  0x11u
#define SHENG_SMART_CHG_GLOBAL_DISABLE 0x10u
#define SHENG_BATTMGR_MTBF_KEEPALIVE_MS 15000u  /* ~15 s periodic keepalive matching iOS 16 NuwaAdsp */
#define SHENG_BATTMGR_KEYBOARD_PLUGIN 0xe4u
#define SHENG_BATTMGR_REQUEST_BYTES 24u
#define SHENG_BATTMGR_ENABLE_BYTES 28u

/* The fields one refresh reads, in order (up to 64: valid/charge_known are uint64_t). */
enum {
    BmStatus, BmPresent, BmCapacity, BmVoltage, BmCurrent, BmTemperature, BmCharge, BmUsbOnline, BmUsbType, BmUsbVoltage,
    BmUsbCurrent, BmTimeToEmpty, BmTimeToFull, BmGauge1Remaining, BmGauge1Full, BmGauge2Remaining, BmGauge2Full, BmFull, BmDesign,
    BmCycles,
    /* the charger's state: port type as charger detection saw it, input current limit and the most the port offers (uA), charge type,
     * thermal level, the charge current the charger runs, the board's view of the adapter (type, watts, PD authenticated), battery
     * authentication of both cells, input suspended */
    BmUsbAdapter, BmUsbLimit, BmUsbMax, BmChargeType, BmThermalLevel, BmChargeCurrent, BmRealType, BmPowerMax, BmPdVerified,
    BmAuthentic, BmSlaveAuthentic, BmInputSuspend, BmSmartChg, BmChgSuspendBatt, BmFields
};

typedef struct {
    int32_t value[BmFields];
    uint64_t valid;               /* bit per field in the latest refresh */
    uint64_t charge_known;        /* last successful status/USB-online readings survive transient errors */
    uint8_t cursor, in_flight, enabled, slow_due;
    uint32_t cycles_done, responses, notifications, errors, timeouts, ignored;
    uint32_t refresh_wanted;      /* a notification asked for a new cycle while one ran */
    int last_timeout;             /* the field the last timeout skipped, -1 none */
    /* the input current limit on a computer's port: what a standard port (SDP) gets, 0 to leave the firmware's; the port type the
     * tries count for; the value due to be sent, the one in flight, tries for this port type, sets the firmware took, the last result
     * (the firmware's, or -60 timed out) */
    uint32_t sdp_limit_ua;
    int32_t limit_port;
    uint32_t limit_due, limit_in_flight, limit_tries, limit_sets;
    int32_t limit_result;
    /* Xiaomi XM_PROP_MTBF_CURRENT (0x5D, mA): readback + ~15 s periodic keepalive on SDP while awake & VBUS >= 4600 mV (0 disables). */
    uint32_t mtbf_target_ma;
    int32_t mtbf_port;
    uint32_t mtbf_due, mtbf_in_flight, mtbf_acked, mtbf_sets;
    uint32_t mtbf_read_due, mtbf_read_in_flight, mtbf_val, mtbf_val_valid;
    uint64_t mtbf_now_ms, mtbf_last_set_ms;
    uint8_t mtbf_tries, mtbf_fail_streak, mtbf_awake;
    int32_t mtbf_result;
    int8_t keyboard_wanted, keyboard_acked, keyboard_in_flight; /* -1 unknown/none, 0 detached, 1 attached */
    uint8_t keyboard_tries;
    uint32_t keyboard_sets;
    int32_t keyboard_result;
    /* Hardware bypass charge limit (0x70 XM_PROP_SMART_CHG) */
    uint32_t smart_chg_want_limit; /* 0 = disabled, else 60..95 */
    uint32_t smart_chg_applied_limit;
    uint8_t  smart_chg_mode;       /* 0 = none, 1 = nav (0x03), 2 = global (0x11) */
    uint8_t  smart_chg_disable_stage; /* 0 = idle, 1 = sent nav/global disable, 2 = sent 0 */
    uint8_t  smart_chg_due;
    uint8_t  smart_chg_in_flight;
    uint8_t  smart_chg_tries;
    uint8_t  smart_chg_faulted;
    uint32_t smart_chg_pending_val;
    int32_t  smart_chg_result;
    /* Direct battery charging suspend (0xdc XM_PROP_CHARGING_SUSPEND_BATTERY) */
    uint8_t  batt_susp_want;
    uint8_t  batt_susp_active;
    uint8_t  batt_susp_due;
    uint8_t  batt_susp_in_flight;
    uint8_t  batt_susp_tries;
    uint8_t  batt_susp_faulted;
    uint32_t batt_susp_pending_val;
    int32_t  batt_susp_result;
    uint32_t chg_wr_ok;
    uint32_t chg_wr_err;
} ShengBattmgr;

/* What a power source shows. Temperatures are hundredths of a degree Celsius, as the firmware reports them. The charge comes from the
 * board's two fuel gauges (remaining over full, both summed) when they answer, else from the battery's capacity property; the board
 * reports the current with discharge positive, the power source with charge positive. */
typedef struct {
    int present, external, charging, fully_charged, critical, charge_inhibited;
    int percent;                  /* 0..100 */
    int charge_known;             /* percent comes from a reading, not a default */
    int external_known, status_known; /* unknown charger state must not publish a disconnect */
    int voltage_mv, current_ma;   /* current: positive while the battery takes charge */
    int temperature, temperature_valid;  /* valid: a reading in the range a battery can have */
    int raw_mah, full_mah, design_mah, cycles;
    int time_to_empty_min, time_to_full_min;  /* -1 unknown */
    uint32_t adapter_family;      /* kIOPSFamilyCode value, 0 when no adapter */
    int adapter_mv, adapter_ma, adapter_watts;
} ShengBatterySnapshot;

enum {BmIgnored = 0, BmAnswer = 1, BmCycleDone = 2, BmNotified = 3, BmEnabled = 4};

void sheng_battmgr_init(ShengBattmgr *b);
/* Queue the latest cover state. Calls are serialized by the battery work loop. */
void sheng_battmgr_keyboard(ShengBattmgr *b, int attached);
/* The notification enable request (sent once the channel is up). */
uint32_t sheng_battmgr_enable_request(uint8_t out[SHENG_BATTMGR_ENABLE_BYTES]);
/* Starts a refresh cycle (no effect while one runs: it is remembered and runs after). slow: also the fields that hardly change. */
void sheng_battmgr_refresh(ShengBattmgr *b, int slow);
/* The next request: the latest keyboard state, a due input current limit, or the running cycle's next field; 0 when nothing is to be
 * sent now (one in flight, or nothing due). */
uint32_t sheng_battmgr_next(ShengBattmgr *b, uint8_t out[SHENG_BATTMGR_REQUEST_BYTES]);
/* The owner's request timer ran out: the field is skipped (a limit set counts as tried). */
void sheng_battmgr_timeout(ShengBattmgr *b);
/* A message from the channel; returns one of the Bm* results. */
int sheng_battmgr_receive(ShengBattmgr *b, const uint8_t *data, uint32_t length);
/* Returns 1 when USB is online as SDP (port==1) with VBUS >= 4600 mV and MTBF keepalive enabled. */
int sheng_battmgr_mtbf_eligible(const ShengBattmgr *b);
/* Advances MTBF keepalive clock; when awake and eligible, queues a 0x62 readback (and rewrite if drifted or >= 15 s elapsed). */
void sheng_battmgr_mtbf_tick(ShengBattmgr *b, uint64_t now_ms, int awake);
/* Configure hardware smart charge limit (0x70, 0=off or 60..95) and battery suspend (0xdc, 0|1). */
void sheng_battmgr_set_charge_limit(ShengBattmgr *b, uint32_t limit_pct);
void sheng_battmgr_set_batt_suspend(ShengBattmgr *b, int suspend);
/* The power source values from the fields read so far. */
void sheng_battmgr_snapshot(const ShengBattmgr *b, ShengBatterySnapshot *s);
/* Rounded battery health percentage clamped to 1..100 (0 when unknown). */
int sheng_battmgr_max_capacity_percent(int full_mah, int design_mah);
/* Human-readable AdapterDetails Description matching AppleSmartBattery/BatteryUI. */
const char *sheng_battmgr_adapter_description(uint32_t adapter_family);

#ifdef __cplusplus
}
#endif
#endif

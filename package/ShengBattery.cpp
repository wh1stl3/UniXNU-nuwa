// SPDX-License-Identifier: BSD-2-Clause-Patent
// The battery as iOS reads it (boot argument battery=1, started by BatteryProbe.cpp; needs adsp=2): an IOPMPowerSource whose
// values come from the battery manager in the audio DSP over the PMIC GLINK channel (ShengBattmgr.c). powerd finds every IOPMPowerSource,
// reads CurrentCapacity/MaxCapacity, IsCharging, ExternalConnected, voltage, amperage and AdapterDetails and listens for the status change
// message updateStatus sends; the status bar, the lock screen's charging state and Settings > Battery follow from that.
//
// Design: everything runs on the service's work loop. The DSP thread's callbacks only copy a message into a small ring and signal an
// IOInterruptEventSource (no provider: a software event), so the DSP thread never waits for this driver. One request is in flight at a
// time; a 2 s timer gives up on an unanswered one. Battery notifications start a refresh at once, and a 60 s timer refreshes in any case
// (the fields that hardly change, every tenth time). Charging itself is the DSP firmware's; writes synchronize keyboard attachment and the input current
// limit on a computer's USB port (ShengBattmgr.c; boot argument usb-sdp-ma, 0 leaves the firmware's limit).
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <libkern/crypto/sha2.h>
#include <sys/random.h>
extern "C" {
#include "ShengAdsp.h"
#include "ShengBattmgr.h"
#include "ShengChargeAuth.h"
#include "NuwaBatteryPolicy.h"
#include "NuwaChargePolicy.h"
#include "NuwaFastChargeGuard.h"
}
extern "C" volatile int32_t native_thermal_now[8] __attribute__((weak_import));
extern "C" volatile uint32_t native_gpu_dcvs[15] __attribute__((weak_import));
namespace {
volatile uint32_t gChgModeReq = 2u; /* NUWA_BYPASS_MODE_AUTO_GAME */
volatile uint32_t gChgLimitReq = 0u;
volatile uint32_t gChgFloorReq = 30u;
volatile uint32_t gChgCfgSeq = 0u;
volatile uint32_t gChgRebootReq = 0u;
volatile uint32_t gChgRebootDone = 0u;
volatile uint32_t gChgDiagMode = 2u;
volatile uint32_t gChgDiagAct = 0u;
volatile uint32_t gChgDiagReason = 0u;
volatile uint32_t gChgDiagLimit = 0u;
volatile uint32_t gChgDiagFloor = 30u;
volatile uint32_t gChgDiagScMode = 0u;
volatile uint32_t gChgDiagScLim = 0u;
volatile uint32_t gChgDiagScRb = 0u;
volatile uint32_t gChgDiagBsAct = 0u;
volatile uint32_t gChgDiagBsRb = 0u;
volatile uint32_t gChgDiagSusp = 0u;
volatile uint32_t gChgDiagWrOk = 0u;
volatile uint32_t gChgDiagWrErr = 0u;
volatile uint32_t gChgDiagScFlt = 0u;
volatile uint32_t gChgDiagBsFlt = 0u;
volatile uint32_t gChgDiagEnt = 0u;
volatile uint32_t gChgDiagEx = 0u;
}

extern "C" void qcom_dwc3_vbus(int) __attribute__((weak_import));
extern "C" {extern volatile uint32_t native_legacy_panel_off __attribute__((weak_import));}
// The USB-C owner (32779) shares this channel: QcomDwc3 asks what is on the cable over UCSI.
extern "C" uint32_t qcom_ucsi_start(uint8_t *) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_receive(const uint8_t *, uint32_t, uint8_t *) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_tick(uint8_t *) __attribute__((weak_import));
extern "C" bool qcom_ucsi_polling(void) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_poll_delay_ms(void) __attribute__((weak_import));
extern "C" uint32_t qcom_ucsi_request_data_host(uint8_t *) __attribute__((weak_import));
extern "C" int qcom_ucsi_data_host(void) __attribute__((weak_import));
extern "C" bool qcom_ucsi_connection(uint32_t *, uint32_t *) __attribute__((weak_import));
extern "C" ShengAdspChannel *sheng_adsp_channel(const char *, uint32_t, uint32_t, int, const ShengAdspClient *, void *) __attribute__((weak_import));
extern "C" int sheng_adsp_send(ShengAdspChannel *, const void *, uint32_t) __attribute__((weak_import));
// [0] stage (1 class up, 2 channel registered, 3 channel up, 4 published; negative: the step that failed), [1] percent, [2] mV,
// [3] mA, [4] temperature (raw), [5] flags (bit 0 present, 1 external, 2 charging, 3 full, 4 notifications enabled), [6] refresh
// cycles, [7] answers, [8] timeouts | errors << 16, [9] notifications, [10] USB type (raw), [11] full mAh, [12] design mAh,
// [13] cycles, [14] messages dropped (ring full) | ignored << 16, [15] send refusals
extern "C" {extern volatile int32_t native_battery_stats[16];}
// The raw readings behind the values: [0] capacity property (hundredths of a percent), [1] gauge 1 remaining, [2] gauge 1 full, [3] gauge 2
// remaining, [4] gauge 2 full, [5] temperature property, [6] current property (uA, discharge positive), [7] valid field bits, [8] the field
// the last timeout skipped (-1 none)
extern "C" {volatile int32_t native_battery_raw[10];}
// The charger as the firmware reports it (-1 no reading): [0] USB online, [1] USB type, [2] adapter type, [3] the board's adapter type,
// [4] input current limit mA, [5] the most the port offers mA, [6] USB mV, [7] USB mA, [8] battery status, [9] charge type, [10] thermal
// level, [11] charge current mA, [12] adapter watts, [13] bits: 0 cell 1 authenticated, 1 cell 2, 2 PD adapter authenticated, 3 input
// suspended (each with bit +8 set when read), [14] limit sets | tries << 8 | port type << 16, [15] last limit result
extern "C" {volatile int32_t native_charger_stats[16];}
extern "C" {volatile int32_t native_charger_auth_stats[32];}

namespace {
// The keyboard thread only writes atomics. This service and its event source live for the platform lifetime.
volatile int gKeyboardAttached = -1;
IOInterruptEventSource *volatile gKeyboardInbox;
volatile uint32_t gChargeAuthEnabled = 0;
volatile uint32_t gChargeAuthOnline = 0;
volatile uint32_t gBattmgrMtbfSets = 0;
volatile uint32_t gBattmgrMtbfTries = 0;
volatile int32_t gBattmgrMtbfResult = 0;
volatile uint32_t gBattmgrMtbfVal = 0;
volatile int32_t gBattmgrPort = -1;
volatile uint32_t gBatNotified = 0;
volatile uint32_t gBatSuppressed = 0;
volatile uint32_t gBatLastRefreshMs = 60000u;
volatile uint64_t gBatLastUpdateMs = 0ULL;
extern "C" uint64_t nuwa_battery_get_age_ms(void) {
    const uint64_t last = __atomic_load_n(&gBatLastUpdateMs, __ATOMIC_RELAXED);
    uint64_t ns = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    const uint64_t nowMs = ns / 1000000ULL;
    return (last && nowMs >= last) ? (nowMs - last) : 0ULL;
}
constexpr uint32_t kRequestMs = 2000, kRefreshMs = 60000, kFastChargeAwakeMs = 5000, kFastChargeDarkMs = 15000, kMtbfKeepaliveMs = SHENG_BATTMGR_MTBF_KEEPALIVE_MS, kNotifyCooldownMs = 2000, kSlowEvery = 10, kRing = 16, kMessage = 560;
uint64_t chargeNowMs() {uint64_t ns; absolutetime_to_nanoseconds(mach_absolute_time(), &ns); return ns / 1000000;}
void chargeRandom(void *bytes, uint32_t count) {read_random(bytes, count);}
void chargeHmac(const uint8_t *key, uint32_t keyBytes, const uint8_t *message, uint32_t bytes, uint8_t digest[32]) {
    uint8_t pad[64], inner[32];
    SHA256_CTX sha;
    for (unsigned i = 0; i < sizeof pad; ++i) pad[i] = (i < keyBytes ? key[i] : 0) ^ 0x36;
    SHA256_Init(&sha); SHA256_Update(&sha, pad, sizeof pad); SHA256_Update(&sha, message, bytes); SHA256_Final(inner, &sha);
    for (unsigned i = 0; i < sizeof pad; ++i) pad[i] ^= 0x36 ^ 0x5c;
    SHA256_Init(&sha); SHA256_Update(&sha, pad, sizeof pad); SHA256_Update(&sha, inner, sizeof inner); SHA256_Final(digest, &sha);
    bzero(pad, sizeof pad); bzero(inner, sizeof inner); bzero(&sha, sizeof sha);
}
const ShengChargeCrypto kChargeCrypto = {chargeRandom, chargeHmac};
}

class AppleSmartBattery : public IOPMPowerSource {
    OSDeclareDefaultStructors(AppleSmartBattery)
    IOWorkLoop *loop = nullptr;
    IOTimerEventSource *request = nullptr, *refresh = nullptr, *mtbfTimer = nullptr;
    IOInterruptEventSource *inbox = nullptr;
    IOSimpleLock *ringLock = nullptr;
    struct {uint32_t length; uint8_t data[kMessage];} ring[kRing];
    uint32_t ringHead = 0, ringCount = 0;
    volatile uint32_t channelUp = 0, channelChanged = 0, channelLost = 0;
    bool wasUp = false, published = false;
    uint32_t refreshes = 0;
    char serial[20] = "NUWABM4820";
    uint32_t bootVoltageMv = 0u;
    ShengBattmgr bm;
    ShengChargeAuth auth;
    struct NuwaFcGuard fcGuard;
    NuwaChargePolicyConfig chgCfg;
    NuwaChargePolicyState chgState;
    NuwaChargePolicyAction chgLastAct;
    uint32_t lastChgCfgSeq = 0u;
    struct nuwa_battery_notify_state notifyState = {};
    bool chargeAuthEnabled = true;
    bool cableKnown = false, cableConnected = false, usbDisconnected = false;
    uint32_t cableGeneration = 0;
    IOTimerEventSource *authTimer = nullptr;
    uint32_t sdpLimit = 0;
    uint32_t mtbfTargetMa = 1500u;
    uint64_t lastCycleMs = 0;
    bool notifyDeferred = false;
    ShengAdspChannel *channel = nullptr;
    IOTimerEventSource *ucsiTimer = nullptr;
    uint8_t ucsiOut[kMessage];
    // Diagnosis (boot argument ucsi-delay, seconds): the first UCSI command (PPM_RESET) waits this long after the channel came up, so the
    // charger rows before it show what the port was doing without the reset.
    uint32_t ucsiDelayMs = 0;
    bool ucsiPending = false;

    bool observeCable() {
        uint32_t generation = 0, status = 0;
        if (!qcom_ucsi_connection || !qcom_ucsi_connection(&generation, &status)) return false;
        const uint64_t now = chargeNowMs();
        const int connected = ((status >> 19) & 1) && !usbDisconnected;
        if (!cableKnown || connected != (int)cableConnected) {
            cableKnown = true;
            cableConnected = (connected != 0);
            cableGeneration = generation;
            if (!connected) usbDisconnected = false;
            sheng_charge_auth_reconnect(&auth, now);
            authTimer->cancelTimeout();
            sheng_battmgr_refresh(&bm, 1);
        } else if (generation != cableGeneration) {
            /* Benign UCSI status/PDO churn while cable remains attached: refresh battmgr without
             * resetting ShengChargeAuth or cancelling authTimer mid-handshake. */
            cableGeneration = generation;
            sheng_battmgr_refresh(&bm, 1);
        }
        const int ucsi_pd = ((status >> 16) & 7) == 3 && !((status >> 20) & 1);
        const int bm_type = ((bm.valid >> BmRealType) & 1u) ? bm.value[BmRealType] : 0;
        const int pd_sink = ucsi_pd || (bm_type >= 6 && bm_type <= 8);
        sheng_charge_auth_observe(&auth, connected, pd_sink ? 6 : 5, now);
        return true;
    }

    void ucsiSend(uint32_t n) {
        if (n) sheng_adsp_send(channel, ucsiOut, n);
        uint32_t delay = 0u;
        if (qcom_ucsi_poll_delay_ms) delay = qcom_ucsi_poll_delay_ms();
        else if (qcom_ucsi_polling && qcom_ucsi_polling()) delay = 250u;
        if (delay > 0u) ucsiTimer->setTimeoutMS(delay);
        else if (!ucsiPending) ucsiTimer->cancelTimeout();
    }
    static void ucsiTick(OSObject *owner, IOTimerEventSource *) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (self && self->wasUp && self->ucsiPending) {
            self->ucsiPending = false;
            if (qcom_ucsi_start) self->ucsiSend(qcom_ucsi_start(self->ucsiOut));
            return;
        }
        if (self && self->wasUp && qcom_ucsi_tick) self->ucsiSend(qcom_ucsi_tick(self->ucsiOut));
    }

    static void dspState(void *context, int up) {
        AppleSmartBattery *self = static_cast<AppleSmartBattery *>(context);
        if (!up) __atomic_store_n(&self->channelLost, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelUp, up ? 1u : 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&self->channelChanged, 1u, __ATOMIC_RELEASE);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }
    static void dspReceive(void *context, const uint8_t *data, uint32_t length) {
        AppleSmartBattery *self = static_cast<AppleSmartBattery *>(context);
        IOSimpleLockLock(self->ringLock);
        if (self->ringCount < kRing && length <= kMessage) {
            auto &slot = self->ring[(self->ringHead + self->ringCount) % kRing];
            memcpy(slot.data, data, length);
            slot.length = length;
            self->ringCount++;
        } else {
            native_battery_stats[14] = native_battery_stats[14] + 1;
        }
        IOSimpleLockUnlock(self->ringLock);
        self->inbox->interruptOccurred(nullptr, nullptr, 0);
    }

    bool isAwake() const {
        if (&native_legacy_panel_off) {
            return __atomic_load_n(&native_legacy_panel_off, __ATOMIC_ACQUIRE) == 0u;
        }
        return true;
    }
    void armMtbfTimer() {
        if (!mtbfTimer) return;
        if (wasUp && isAwake() && sheng_battmgr_mtbf_eligible(&bm) && bm.mtbf_fail_streak < 3) {
            mtbfTimer->setTimeoutMS(kMtbfKeepaliveMs);
        } else {
            mtbfTimer->cancelTimeout();
        }
    }
    void pump() {
        if (!wasUp) return;
        if (auth.pending || bm.in_flight || bm.limit_in_flight || bm.mtbf_read_in_flight || bm.mtbf_in_flight || bm.keyboard_in_flight >= 0) return;
        uint8_t out[SHENG_CHARGE_REQUEST_BYTES];
        uint32_t n = sheng_battmgr_next(&bm, out);
        if (!n) {
            if (auth.state == ChargeHostRole) {
                auth.host_ready = qcom_ucsi_data_host ? qcom_ucsi_data_host() : -95;
                if (!auth.host_ready && qcom_ucsi_request_data_host) ucsiSend(qcom_ucsi_request_data_host(ucsiOut));
            }
            n = sheng_charge_auth_next(&auth, chargeNowMs(), out);
        }
        if (!n) {
            const uint32_t delay = sheng_charge_auth_wait_ms(&auth, chargeNowMs());
            if (delay) authTimer->setTimeoutMS(delay);
            return;
        }
        if (sheng_adsp_send(channel, out, n)) native_battery_stats[15] = native_battery_stats[15] + 1;  // the timer skips the field
        request->setTimeoutMS(kRequestMs);
    }
    void number(const char *key, int64_t value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        OSNumber *n = OSNumber::withNumber((unsigned long long)value, 32);
        if (symbol && n) setPSProperty(symbol, n);
        OSSafeReleaseNULL(n); OSSafeReleaseNULL(symbol);
    }
    void flag(const char *key, bool value) {
        const OSSymbol *symbol = OSSymbol::withCString(key);
        if (symbol) setPSProperty(symbol, value ? kOSBooleanTrue : kOSBooleanFalse);
        OSSafeReleaseNULL(symbol);
    }
    void recordRaw() {
        static const int fields[8] = {BmCapacity, BmGauge1Remaining, BmGauge1Full, BmGauge2Remaining, BmGauge2Full, BmTemperature, BmCurrent, -1};
        for (unsigned i = 0; i < 7; ++i) native_battery_raw[i] = (bm.valid >> fields[i]) & 1 ? bm.value[fields[i]] : -999999;
        native_battery_raw[7] = (int32_t)bm.valid;
        native_battery_raw[8] = bm.last_timeout;
        static const int charger[13] = {BmUsbOnline, BmUsbType, BmUsbAdapter, BmRealType, BmUsbLimit, BmUsbMax, BmUsbVoltage, BmUsbCurrent,
                                        BmStatus, BmChargeType, BmThermalLevel, BmChargeCurrent, BmPowerMax};
        static const int milli[13] = {0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0};
        if (qcom_dwc3_vbus && (bm.valid >> BmUsbOnline) & 1) qcom_dwc3_vbus(bm.value[BmUsbOnline]);
        for (unsigned i = 0; i < 13; ++i)
            native_charger_stats[i] = (bm.valid >> charger[i]) & 1 ? (milli[i] ? bm.value[charger[i]] / 1000 : bm.value[charger[i]]) : -1;
        static const int bits[4] = {BmAuthentic, BmSlaveAuthentic, BmPdVerified, BmInputSuspend};
        int32_t flags = 0;
        for (unsigned i = 0; i < 4; ++i)
            if ((bm.valid >> bits[i]) & 1) flags |= (bm.value[bits[i]] != 0) << i | 1 << (i + 8);
        native_charger_stats[13] = flags;
        native_charger_stats[14] = (int32_t)(bm.limit_sets | bm.limit_tries << 8 | (uint32_t)(bm.limit_port & 0xff) << 16);
        native_charger_stats[15] = bm.limit_result;
    }
    void publish() {
        ShengBatterySnapshot s;
        sheng_battmgr_snapshot(&bm, &s);
        setBatteryInstalled(s.present);
        if (s.external_known) {
            setExternalConnected(s.external);
            setExternalChargeCapable(s.external && !s.charge_inhibited);
            // powerd reads AppleRawExternalConnected to decide whether displayed capacity may rise while charging.
            flag("AppleRawExternalConnected", s.external);
        }
        flag("BypassCharging", chgState.bypass_active != 0u);
        if (s.external_known && s.status_known) setIsCharging(s.charging);
        if (s.voltage_mv > 0 && bootVoltageMv == 0u) bootVoltageMv = (uint32_t)s.voltage_mv;
        setAtWarnLevel(s.present && s.external_known && !s.external && s.percent <= 20);
        setAtCriticalLevel(s.critical);
        setCurrentCapacity((unsigned)s.percent);
        setMaxCapacity(100);
        setVoltage((unsigned)(s.voltage_mv > 0 ? s.voltage_mv : 0));
        __atomic_store_n(&gBatLastUpdateMs, chargeNowMs(), __ATOMIC_RELAXED);
        if (s.voltage_mv > 0) number("AppleRawBatteryVoltage", s.voltage_mv);
        if (bootVoltageMv > 0u) number("BootVoltage", bootVoltageMv);
        setAmperage(s.current_ma);
        if (s.cycles > 0 || ((bm.valid >> BmCycles) & UINT64_C(1))) setCycleCount((unsigned)(s.cycles > 0 ? s.cycles : 0));
        const unsigned tte = s.time_to_empty_min >= 0 ? (unsigned)s.time_to_empty_min : 0xffffu;
        const unsigned ttf = s.time_to_full_min >= 0 ? (unsigned)s.time_to_full_min : 0xffffu;
        setTimeRemaining(s.charging ? ttf : tte);
        number("AvgTimeToEmpty", tte);
        number("AvgTimeToFull", ttf);
        number("BestAdapterIndex", s.external ? 0 : -1);
        {
            clock_sec_t wallSecs = 0;
            clock_nsec_t wallNsecs = 0;
            clock_get_calendar_nanotime(&wallSecs, &wallNsecs);
            if (wallSecs > 0) {
                const OSSymbol *utKey = OSSymbol::withCString("UpdateTime");
                OSNumber *utNum = OSNumber::withNumber((unsigned long long)wallSecs, 64);
                if (utKey && utNum) setPSProperty(utKey, utNum);
                OSSafeReleaseNULL(utNum);
                OSSafeReleaseNULL(utKey);
            }
        }
        if (s.external_known && s.status_known) flag("FullyCharged", s.fully_charged);
        number("InstantAmperage", s.current_ma);
        if (s.temperature_valid) {
            number("Temperature", s.temperature);
            number("VirtualTemperature", s.temperature);
        }
        if (s.raw_mah > 0) number("AppleRawCurrentCapacity", s.raw_mah);
        if (s.full_mah > 0) {number("AppleRawMaxCapacity", s.full_mah); number("NominalChargeCapacity", s.full_mah);}
        if (s.design_mah > 0) number("DesignCapacity", s.design_mah);
        const int maxCapPct = sheng_battmgr_max_capacity_percent(s.full_mah, s.design_mah);
        if (maxCapPct > 0) number("MaximumCapacityPercent", maxCapPct);
        if (OSString *serStr = OSString::withCString(serial)) {
            const OSSymbol *serKey = OSSymbol::withCString("Serial");
            if (serKey) setPSProperty(serKey, serStr);
            OSSafeReleaseNULL(serKey);
            serStr->release();
        }
        if (OSDictionary *bdata = OSDictionary::withCapacity(10)) {
            auto putU32 = [bdata](const char *k, int64_t v) {
                OSNumber *num = OSNumber::withNumber((unsigned long long)v, 32);
                if (num) { bdata->setObject(k, num); num->release(); }
            };
            putU32("CycleCount", s.cycles > 0 ? s.cycles : 0);
            if (s.design_mah > 0) putU32("DesignCapacity", s.design_mah);
            if (s.full_mah > 0) {
                putU32("FullChargeCapacity", s.full_mah);
                putU32("NominalChargeCapacity", s.full_mah);
            }
            putU32("MaxCapacity", 100);
            if (maxCapPct > 0) putU32("MaximumCapacityPercent", maxCapPct);
            putU32("StateOfCharge", s.percent);
            if (s.voltage_mv > 0) putU32("Voltage", s.voltage_mv);
            putU32("Flags", s.charging ? 0 : 0x0080);
            if (OSString *sObj = OSString::withCString(serial)) {
                bdata->setObject("Serial", sObj);
                sObj->release();
            }
            const OSSymbol *bdKey = OSSymbol::withCString("BatteryData");
            if (bdKey) setPSProperty(bdKey, bdata);
            OSSafeReleaseNULL(bdKey);
            bdata->release();
        }
        OSDictionary *adapter = OSDictionary::withCapacity(6);
        if (adapter) {
            OSNumber *family = OSNumber::withNumber(s.adapter_family, 32);
            if (family) {adapter->setObject(kIOPMPSAdapterDetailsFamilyKey, family); family->release();}
            if (OSString *desc = OSString::withCString(sheng_battmgr_adapter_description(s.adapter_family))) {
                adapter->setObject("Description", desc);
                desc->release();
            }
            if (s.external) {
                OSNumber *w = OSNumber::withNumber((unsigned long long)s.adapter_watts, 32), *mv = OSNumber::withNumber((unsigned long long)s.adapter_mv, 32),
                         *ma = OSNumber::withNumber((unsigned long long)s.adapter_ma, 32);
                if (w) {adapter->setObject(kIOPMPSAdapterDetailsWattsKey, w); w->release();}
                if (mv) {adapter->setObject(kIOPMPSAdapterDetailsVoltage, mv); mv->release();}
                if (ma) {adapter->setObject(kIOPMPSAdapterDetailsAmperageKey, ma); ma->release();}
            }
            const OSSymbol *key = OSSymbol::withCString(kIOPMPSAdapterDetailsKey);
            if (key) setPSProperty(key, adapter);
            OSSafeReleaseNULL(key);
            adapter->release();
        }
        native_battery_stats[1] = s.percent; native_battery_stats[2] = s.voltage_mv; native_battery_stats[3] = s.current_ma;
        native_battery_stats[4] = s.temperature;
        native_battery_stats[5] = s.present | s.external << 1 | s.charging << 2 | s.fully_charged << 3 | bm.enabled << 4;
        native_battery_stats[10] = (bm.valid >> BmUsbType) & 1 ? bm.value[BmUsbType] : -1;
        native_battery_stats[11] = s.full_mah; native_battery_stats[12] = s.design_mah; native_battery_stats[13] = s.cycles;
        recordRaw();
        if (!published && !s.charge_known) return;  // no charge reading yet: 0 % would read as an empty battery
        if (!published) {
            // The properties are in place before anyone finds the service.
            published = true;
            registerService();
            native_battery_stats[0] = 4;
            printf("[nuwa-battery] published: pct=%d%% mv=%d ma=%d ext=%d chg=%d full=%d cap=%d/%d temp=%d(%d)\n",
                   s.percent, s.voltage_mv, s.current_ma, s.external, s.charging, s.fully_charged,
                   s.full_mah, s.design_mah, s.temperature, s.temperature_valid);
        }
        if (nuwa_battery_should_notify(&notifyState, &s, isAwake() ? 1 : 0, chargeNowMs())) {
            __atomic_store_n(&gBatNotified, notifyState.notified, __ATOMIC_RELAXED);
            updateStatus();
        } else {
            __atomic_store_n(&gBatSuppressed, notifyState.suppressed, __ATOMIC_RELAXED);
        }
    }
    void counters() {
        native_battery_stats[6] = (int32_t)bm.cycles_done;
        native_battery_stats[7] = (int32_t)bm.responses;
        native_battery_stats[8] = (int32_t)(bm.timeouts | bm.errors << 16);
        native_battery_stats[9] = (int32_t)bm.notifications;
        native_battery_stats[14] = (native_battery_stats[14] & 0xffff) | (int32_t)(bm.ignored << 16);
        native_charger_auth_stats[0] = (int32_t)auth.state;
        native_charger_auth_stats[1] = (int32_t)auth.generation;
        native_charger_auth_stats[2] = auth.result; native_charger_auth_stats[3] = auth.last_result;
        native_charger_auth_stats[4] = (int32_t)auth.gauge_verified; native_charger_auth_stats[5] = (int32_t)auth.adapter_verified;
        native_charger_auth_stats[6] = auth.pending ? (int32_t)(auth.opcode | auth.property << 8) : 0;
        native_charger_auth_stats[7] = (int32_t)auth.reads; native_charger_auth_stats[8] = (int32_t)auth.writes;
        native_charger_auth_stats[9] = (int32_t)auth.errors; native_charger_auth_stats[10] = (int32_t)auth.timeouts;
        native_charger_auth_stats[11] = (int32_t)auth.retries; native_charger_auth_stats[12] = auth.host_ready;
        native_charger_auth_stats[13] = (int32_t)auth.diagnostic_valid;
        for (unsigned i = 0; i < ChargeDiagnosticCount; ++i)
            native_charger_auth_stats[14+i] = (auth.diagnostic_valid >> i) & 1 ? auth.diagnostic[i] : -1;
        __atomic_store_n(&gChargeAuthEnabled, (uint32_t)auth.enabled, __ATOMIC_RELAXED);
        __atomic_store_n(&gChargeAuthOnline, (uint32_t)auth.online, __ATOMIC_RELAXED);
        __atomic_store_n(&gBattmgrMtbfSets, bm.mtbf_sets, __ATOMIC_RELAXED);
        __atomic_store_n(&gBattmgrMtbfTries, bm.mtbf_tries, __ATOMIC_RELAXED);
        __atomic_store_n(&gBattmgrMtbfResult, bm.mtbf_result, __ATOMIC_RELAXED);
        __atomic_store_n(&gBattmgrMtbfVal, bm.mtbf_val_valid ? bm.mtbf_val : 0u, __ATOMIC_RELAXED);
        const int port = ((bm.valid >> BmUsbAdapter) & 1u) ? bm.value[BmUsbAdapter]
                       : ((bm.valid >> BmUsbType) & 1u) ? bm.value[BmUsbType] : -1;
        __atomic_store_n(&gBattmgrPort, port, __ATOMIC_RELAXED);
    }
    void evaluateChargePolicy() {
        const uint32_t seq = __atomic_load_n(&gChgCfgSeq, __ATOMIC_ACQUIRE);
        if (seq != lastChgCfgSeq) {
            lastChgCfgSeq = seq;
            chgCfg.bypass_mode = __atomic_load_n(&gChgModeReq, __ATOMIC_RELAXED);
            chgCfg.limit_soc = nuwa_chg_clamp_limit(__atomic_load_n(&gChgLimitReq, __ATOMIC_RELAXED));
            chgCfg.bypass_floor = nuwa_chg_clamp_floor(__atomic_load_n(&gChgFloorReq, __ATOMIC_RELAXED));
        }
        if (__atomic_load_n(&gChgRebootReq, __ATOMIC_ACQUIRE)) {
            sheng_battmgr_set_batt_suspend(&bm, 0);
            sheng_battmgr_set_charge_limit(&bm, 0u);
            __atomic_store_n(&gChgRebootDone, 1u, __ATOMIC_RELEASE);
            return;
        }
        ShengBatterySnapshot s;
        sheng_battmgr_snapshot(&bm, &s);
        int32_t max_soc = 0;
        if (&native_thermal_now) {
            static const unsigned kSocIdx[4] = {0u, 1u, 2u, 4u};
            for (unsigned k = 0; k < 4u; ++k) {
                const int32_t mc = __atomic_load_n(&native_thermal_now[kSocIdx[k]], __ATOMIC_RELAXED);
                if (mc > -100000 && mc > max_soc) max_soc = mc;
            }
        }
        const int gpu_busy = (&native_gpu_dcvs) ? (int)__atomic_load_n(&native_gpu_dcvs[4], __ATOMIC_RELAXED) : 0;
        const int port = ((bm.valid >> BmUsbAdapter) & UINT64_C(1)) ? bm.value[BmUsbAdapter]
                       : ((bm.valid >> BmUsbType) & UINT64_C(1)) ? bm.value[BmUsbType] : 0;
        NuwaChargePolicyInput in = {
            s.external,
            s.charge_known ? s.percent : -1,
            isAwake() ? 0 : 1,
            s.adapter_mv,
            s.adapter_watts,
            s.adapter_ma,
            port,
            gpu_busy,
            max_soc,
            s.temperature_valid ? s.temperature : 0
        };
        nuwa_chg_policy_step(&chgCfg, &chgState, &in, &chgLastAct);
        sheng_battmgr_set_charge_limit(&bm, chgLastAct.want_smart_chg_limit);
        sheng_battmgr_set_batt_suspend(&bm, chgLastAct.want_batt_suspend ? 1 : 0);
        __atomic_store_n(&gChgDiagMode, chgCfg.bypass_mode, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagAct, chgState.bypass_active, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagReason, chgState.last_reason, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagLimit, chgCfg.limit_soc, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagFloor, chgCfg.bypass_floor, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagScMode, bm.smart_chg_mode, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagScLim, bm.smart_chg_applied_limit, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagScRb, ((bm.valid >> BmSmartChg) & UINT64_C(1)) ? (uint32_t)bm.value[BmSmartChg] : 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagBsAct, bm.batt_susp_active, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagBsRb, ((bm.valid >> BmChgSuspendBatt) & UINT64_C(1)) ? (uint32_t)bm.value[BmChgSuspendBatt] : 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagSusp, ((bm.valid >> BmInputSuspend) & UINT64_C(1)) ? (uint32_t)bm.value[BmInputSuspend] : 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagWrOk, bm.chg_wr_ok, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagWrErr, bm.chg_wr_err, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagScFlt, bm.smart_chg_faulted, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagBsFlt, bm.batt_susp_faulted, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagEnt, chgState.entries, __ATOMIC_RELAXED);
        __atomic_store_n(&gChgDiagEx, chgState.exits, __ATOMIC_RELAXED);
    }
    void handle(int result) {
        if (result == BmCycleDone) {
            lastCycleMs = chargeNowMs();
            notifyDeferred = false;
            publish();
            armMtbfTimer();
            {
                const int ext = ((bm.valid >> BmUsbOnline) & 1u) ? (bm.value[BmUsbOnline] != 0) : 0;
                const int rtype = ((bm.valid >> BmRealType) & 1u) ? bm.value[BmRealType] : 0;
                const int pd_on = (rtype >= 6 && rtype <= 8) || (bm.value[BmUsbVoltage] >= 6500000);
                struct NuwaFcInput fci = {
                    ext, pd_on ? 1 : 0,
                    ((bm.valid >> BmTemperature) & 1u) ? 1 : 0,
                    bm.value[BmTemperature],
                    bm.value[BmUsbVoltage] / 1000,
                    bm.value[BmVoltage] / 1000,
                    bm.value[BmUsbCurrent] / 1000,
                    bm.value[BmCurrent] / 1000
                };
                struct NuwaFcAction fca;
                nuwa_fc_guard_step(&fcGuard, &fci, &fca);
                if (fca.revoke_pd_verified && auth.adapter_verified) {
                    sheng_charge_auth_revoke(&auth, lastCycleMs);
                }
                if (ext && pd_on) {
                    const uint32_t rfshMs = isAwake() ? kFastChargeAwakeMs : kFastChargeDarkMs;
                    __atomic_store_n(&gBatLastRefreshMs, rfshMs, __ATOMIC_RELAXED);
                    refresh->setTimeoutMS(rfshMs);
                } else {
                    __atomic_store_n(&gBatLastRefreshMs, kRefreshMs, __ATOMIC_RELAXED);
                }
                evaluateChargePolicy();
            }
            if (!observeCable() && (bm.valid >> BmUsbOnline) & 1) {
                int type = (bm.valid >> BmUsbAdapter) & 1 ? bm.value[BmUsbAdapter] : 0;
                if (!type && (bm.valid >> BmUsbType) & 1) type = bm.value[BmUsbType];
                if (type < 6 && (bm.valid >> BmRealType) & 1 && bm.value[BmRealType] >= 6 && bm.value[BmRealType] <= 8)
                    type = bm.value[BmRealType];
                sheng_charge_auth_observe(&auth, bm.value[BmUsbOnline], type, chargeNowMs());
            }
        }
        pump();
        counters();
    }

    static void inboxAction(OSObject *owner, IOInterruptEventSource *, int) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (!self || !self->channel) return;
        if (__atomic_exchange_n(&self->channelChanged, 0u, __ATOMIC_ACQ_REL)) {
            const bool up = __atomic_load_n(&self->channelUp, __ATOMIC_ACQUIRE) != 0;
            // A down/up pair may coalesce into one event. Remember the loss so the latest cover state is always replayed.
            if (__atomic_exchange_n(&self->channelLost, 0u, __ATOMIC_ACQ_REL)) {
                self->request->cancelTimeout();
                self->authTimer->cancelTimeout();
                self->refresh->cancelTimeout();
                if (self->ucsiTimer) self->ucsiTimer->cancelTimeout();
                self->ucsiPending = false;
                self->lastCycleMs = 0;
                self->notifyDeferred = false;
                sheng_battmgr_init(&self->bm);
                sheng_charge_auth_init(&self->auth, self->chargeAuthEnabled ? &kChargeCrypto : nullptr);
                self->auth.single_cell = 1u;
                nuwa_fc_guard_init(&self->fcGuard);
                self->cableKnown = self->usbDisconnected = false;
                self->bm.sdp_limit_ua = self->sdpLimit;
                self->bm.mtbf_target_ma = self->mtbfTargetMa;
                self->wasUp = false;
            }
            const bool before = self->wasUp;
            self->wasUp = up;
            if (up && !before) {
                const int attached = __atomic_load_n(&gKeyboardAttached, __ATOMIC_ACQUIRE);
                if (attached >= 0) sheng_battmgr_keyboard(&self->bm, attached);
                native_battery_stats[0] = self->published ? 4 : 3;
                uint8_t enable[SHENG_BATTMGR_ENABLE_BYTES];
                sheng_adsp_send(self->channel, enable, sheng_battmgr_enable_request(enable));
                if (qcom_ucsi_start && self->ucsiDelayMs) {self->ucsiPending = true; self->ucsiTimer->setTimeoutMS(self->ucsiDelayMs);}
                else if (qcom_ucsi_start) self->ucsiSend(qcom_ucsi_start(self->ucsiOut));
                sheng_battmgr_refresh(&self->bm, 1);
                self->pump();
                self->refresh->setTimeoutMS(kRefreshMs);
            }
            if (!up && before) {
                self->request->cancelTimeout(); self->authTimer->cancelTimeout();
                self->refresh->cancelTimeout();
                if (self->mtbfTimer) self->mtbfTimer->cancelTimeout();
                if (self->ucsiTimer) self->ucsiTimer->cancelTimeout();
                self->ucsiPending = false;
                self->lastCycleMs = 0;
                self->notifyDeferred = false;
                sheng_battmgr_init(&self->bm); self->bm.sdp_limit_ua = self->sdpLimit;
                self->bm.mtbf_target_ma = self->mtbfTargetMa;
                sheng_charge_auth_init(&self->auth, self->chargeAuthEnabled ? &kChargeCrypto : nullptr);
                self->cableKnown = self->usbDisconnected = false;
            }
        }
        const int attached = __atomic_load_n(&gKeyboardAttached, __ATOMIC_ACQUIRE);
        if (self->wasUp && attached >= 0) {
            sheng_battmgr_keyboard(&self->bm, attached);
            self->pump();
        }
        for (;;) {
            uint8_t data[kMessage];
            uint32_t length = 0;
            IOSimpleLockLock(self->ringLock);
            if (self->ringCount) {
                auto &slot = self->ring[self->ringHead];
                length = slot.length;
                memcpy(data, slot.data, length);
                self->ringHead = (self->ringHead + 1) % kRing;
                self->ringCount--;
            }
            IOSimpleLockUnlock(self->ringLock);
            if (!length) break;
            if (qcom_ucsi_receive && length >= 4 && (data[0] | data[1] << 8 | data[2] << 16 | (uint32_t)data[3] << 24) == 32779u) {
                self->ucsiSend(qcom_ucsi_receive(data, length, self->ucsiOut));
                self->observeCable();
                self->pump();
                continue;
            }
            if (sheng_charge_auth_receive(&self->auth, data, length, chargeNowMs())) {
                self->request->cancelTimeout();
                if (self->auth.state == ChargeDiagnostics && !self->auth.diagnostic_cursor)
                    sheng_battmgr_refresh(&self->bm, 1);
                self->handle(BmAnswer);
                continue;
            }
            const bool isBattmgrNotify = length >= 12 &&
                (data[0] | data[1] << 8 | data[2] << 16 | (uint32_t)data[3] << 24) == SHENG_BATTMGR_OWNER &&
                (data[8] | data[9] << 8 | data[10] << 16 | (uint32_t)data[11] << 24) == SHENG_BATTMGR_OP_NOTIFICATION;
            if (isBattmgrNotify) {
                const uint64_t now = chargeNowMs();
                if (self->bm.cursor != 0xff || (self->lastCycleMs && now - self->lastCycleMs < kNotifyCooldownMs)) {
                    self->bm.notifications++;
                    if (!self->notifyDeferred) {
                        self->notifyDeferred = true;
                        const uint64_t elapsed = self->lastCycleMs && now >= self->lastCycleMs ? now - self->lastCycleMs : 0;
                        const uint32_t waitMs = elapsed < kNotifyCooldownMs ? (uint32_t)(kNotifyCooldownMs - elapsed) : 250u;
                        self->refresh->setTimeoutMS(waitMs < 200u ? 200u : waitMs);
                    }
                    self->counters();
                    continue;
                }
            }
            const bool onlineReply = self->bm.in_flight && self->bm.cursor == BmUsbOnline;
            const int result = sheng_battmgr_receive(&self->bm, data, length);
            if (onlineReply && (result == BmAnswer || result == BmCycleDone) && (self->bm.valid >> BmUsbOnline) & 1) {
                self->usbDisconnected = self->bm.value[BmUsbOnline] == 0;
                if (self->usbDisconnected) {
                    sheng_charge_auth_observe(&self->auth, 0, 0, chargeNowMs());
                    self->authTimer->cancelTimeout();
                }
            }
            if (result == BmAnswer || result == BmCycleDone) self->request->cancelTimeout();
            self->handle(result);
        }
    }
    static void requestAction(OSObject *owner, IOTimerEventSource *) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (!self || !self->wasUp) return;
        if (self->auth.pending) {
            sheng_charge_auth_timeout(&self->auth, chargeNowMs()); self->handle(BmAnswer); return;
        }
        const uint32_t before = self->bm.cycles_done;
        sheng_battmgr_timeout(&self->bm);
        self->handle(self->bm.cycles_done != before ? BmCycleDone : BmAnswer);
    }
    static void refreshAction(OSObject *owner, IOTimerEventSource *sender) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (!self || !self->wasUp) return;
        if (self->notifyDeferred) {
            self->notifyDeferred = false;
            sheng_battmgr_refresh(&self->bm, 0);
        } else {
            sheng_battmgr_refresh(&self->bm, ++self->refreshes % kSlowEvery == 0);
        }
        self->bm.mtbf_now_ms = chargeNowMs();
        self->bm.mtbf_awake = self->isAwake() ? 1u : 0u;
        self->handle(BmAnswer);
        self->armMtbfTimer();
        sender->setTimeoutMS(kRefreshMs);
    }
    static void mtbfAction(OSObject *owner, IOTimerEventSource *) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (!self || !self->wasUp) return;
        sheng_battmgr_mtbf_tick(&self->bm, chargeNowMs(), self->isAwake() ? 1 : 0);
        self->handle(BmAnswer);
        self->armMtbfTimer();
    }
    static void authAction(OSObject *owner, IOTimerEventSource *) {
        AppleSmartBattery *self = OSDynamicCast(AppleSmartBattery, owner);
        if (self && self->wasUp) self->handle(BmAnswer);
    }

public:
    void initSerial() {
        uint64_t hash = 0xcbf29ce484222325ULL;
        bool got = false;
        if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
            if (OSData *chip = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"))) {
                const uint8_t *bytes = (const uint8_t *)chip->getBytesNoCopy();
                const unsigned len = chip->getLength();
                if (bytes && len > 0u) {
                    for (unsigned i = 0; i < len; ++i) {
                        hash ^= bytes[i];
                        hash *= 0x100000001b3ULL;
                    }
                    got = true;
                }
            }
            chosen->release();
        }
        if (got) {
            snprintf(serial, sizeof(serial), "NUWA%012llX", (unsigned long long)(hash & 0xFFFFFFFFFFFFULL));
        } else {
            strlcpy(serial, "NUWABM4820", sizeof(serial));
        }
    }
    bool startBattery() {
        initSerial();
        sheng_battmgr_init(&bm);
        uint32_t authentication = 0;  // nuwa: pure read-only battmgr by default; opt-in via charge-auth=1
        PE_parse_boot_argn("charge-auth", &authentication, sizeof authentication);
        chargeAuthEnabled = authentication != 0;
        sheng_charge_auth_init(&auth, chargeAuthEnabled ? &kChargeCrypto : nullptr);
        auth.single_cell = 1u;
        nuwa_fc_guard_init(&fcGuard);
        nuwa_chg_policy_init(&chgState, &chgCfg);
        memset(&chgLastAct, 0, sizeof(chgLastAct));
        {
            uint32_t v = 0;
            if (PE_parse_boot_argn("chg-bypass", &v, sizeof v) && v <= 2u) chgCfg.bypass_mode = v;
            if (PE_parse_boot_argn("chg-limit", &v, sizeof v)) chgCfg.limit_soc = nuwa_chg_clamp_limit(v);
            if (PE_parse_boot_argn("chg-bypass-floor", &v, sizeof v)) chgCfg.bypass_floor = nuwa_chg_clamp_floor(v);
            __atomic_store_n(&gChgModeReq, chgCfg.bypass_mode, __ATOMIC_RELAXED);
            __atomic_store_n(&gChgLimitReq, chgCfg.limit_soc, __ATOMIC_RELAXED);
            __atomic_store_n(&gChgFloorReq, chgCfg.bypass_floor, __ATOMIC_RELAXED);
            __atomic_store_n(&gChgDiagMode, chgCfg.bypass_mode, __ATOMIC_RELAXED);
            __atomic_store_n(&gChgDiagLimit, chgCfg.limit_soc, __ATOMIC_RELAXED);
            __atomic_store_n(&gChgDiagFloor, chgCfg.bypass_floor, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&gChargeAuthEnabled, (uint32_t)auth.enabled, __ATOMIC_RELAXED);
        __atomic_store_n(&gChargeAuthOnline, 0u, __ATOMIC_RELAXED);
        uint32_t ma = 0;
        if (PE_parse_boot_argn("usb-sdp-ma", &ma, sizeof ma)) bm.sdp_limit_ua = ma > 3000 ? 3000000u : ma * 1000u;
        sdpLimit = bm.sdp_limit_ua;
        uint32_t mtbf = 1500u;
        if (PE_parse_boot_argn("usb-mtbf", &mtbf, sizeof mtbf)) bm.mtbf_target_ma = mtbf > 3000u ? 3000u : mtbf;
        mtbfTargetMa = bm.mtbf_target_ma;
        uint32_t delay = 0;
        if (PE_parse_boot_argn("ucsi-delay", &delay, sizeof delay)) ucsiDelayMs = delay > 600 ? 600000u : delay * 1000u;
        loop = IOWorkLoop::workLoop();
        ringLock = IOSimpleLockAlloc();
        inbox = IOInterruptEventSource::interruptEventSource(this, &AppleSmartBattery::inboxAction);
        request = IOTimerEventSource::timerEventSource(this, &AppleSmartBattery::requestAction);
        refresh = IOTimerEventSource::timerEventSource(this, &AppleSmartBattery::refreshAction);
        mtbfTimer = IOTimerEventSource::timerEventSource(this, &AppleSmartBattery::mtbfAction);
        ucsiTimer = IOTimerEventSource::timerEventSource(this, &AppleSmartBattery::ucsiTick);
        authTimer = IOTimerEventSource::timerEventSource(this, &AppleSmartBattery::authAction);
        if (!loop || !ringLock || !inbox || !request || !refresh || !mtbfTimer || !ucsiTimer || !authTimer || loop->addEventSource(inbox) != kIOReturnSuccess ||
            loop->addEventSource(request) != kIOReturnSuccess || loop->addEventSource(refresh) != kIOReturnSuccess ||
            loop->addEventSource(mtbfTimer) != kIOReturnSuccess || loop->addEventSource(ucsiTimer) != kIOReturnSuccess ||
            loop->addEventSource(authTimer) != kIOReturnSuccess)
            return false;
        native_battery_stats[0] = 1;
        const ShengAdspClient client = {&AppleSmartBattery::dspState, &AppleSmartBattery::dspReceive};
        channel = sheng_adsp_channel ? sheng_adsp_channel("PMIC_RTR_ADSP_APPS", 1024, 4, 0, &client, this) : nullptr;
        if (!channel) return false;
        native_battery_stats[0] = 2;
        __atomic_store_n(&gKeyboardInbox, inbox, __ATOMIC_RELEASE);
        inbox->interruptOccurred(nullptr, nullptr, 0);  // replay a cover state received before this service started
        return true;
    }
};
OSDefineMetaClassAndStructors(AppleSmartBattery, IOPMPowerSource)

// Called by BatteryProbe.cpp once this file's classes are registered.
extern "C" void sheng_battery_start(void) {
    AppleSmartBattery *battery = OSTypeAlloc(AppleSmartBattery);
    if (!battery || !battery->init() || !battery->attach(IOService::getPlatform())) {
        if (battery) battery->release();
        native_battery_stats[0] = -1;
        return;
    }
    if (!battery->startBattery()) {
        native_battery_stats[0] = native_battery_stats[0] > 0 ? -native_battery_stats[0] - 1 : -1;
        battery->detach(IOService::getPlatform());
        battery->release();
        return;
    }
    battery->release();  // the platform's attachment keeps it
}

// Nonblocking handoff; PMIC requests stay on the battery work loop and share its one-request queue.
extern "C" void sheng_battery_keyboard_attached(int attached) {
    __atomic_store_n(&gKeyboardAttached, attached ? 1 : 0, __ATOMIC_RELEASE);
    IOInterruptEventSource *event = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (event) event->interruptOccurred(nullptr, nullptr, 0);
}

extern "C" void nuwa_charge_auth_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    snprintf(buf, cap, "AUTH en=%u st=%u on=%u gv=%x av=%x rd=%u wr=%u err=%u to=%u res=%d",
             (unsigned)__atomic_load_n(&gChargeAuthEnabled, __ATOMIC_RELAXED),
             (unsigned)native_charger_auth_stats[0],
             (unsigned)__atomic_load_n(&gChargeAuthOnline, __ATOMIC_RELAXED),
             (unsigned)native_charger_auth_stats[4],
             (unsigned)native_charger_auth_stats[5],
             (unsigned)native_charger_auth_stats[7],
             (unsigned)native_charger_auth_stats[8],
             (unsigned)native_charger_auth_stats[9],
             (unsigned)native_charger_auth_stats[10],
             (int)native_charger_auth_stats[2]);
}

extern "C" void nuwa_battery_diag_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    const uint32_t toErr = (uint32_t)native_battery_stats[8];
    const uint32_t ign = ((uint32_t)native_battery_stats[14]) >> 16;
    const uint32_t limSets = ((uint32_t)native_charger_stats[14]) & 0xffu;
    snprintf(buf, cap,
             "BAT cyc=%d rsp=%d ntf=%d to=%u err=%u ign=%u port=%d lim=%u/%d mtbf=%u/%u/%d/%umA usb=%d/%dmV icl=%d/%dmA upd=%u/%u rfsh=%ums",
             (int)native_battery_stats[6],
             (int)native_battery_stats[7],
             (int)native_battery_stats[9],
             (unsigned)(toErr & 0xffffu),
             (unsigned)(toErr >> 16),
             (unsigned)ign,
             (int)__atomic_load_n(&gBattmgrPort, __ATOMIC_RELAXED),
             (unsigned)limSets,
             (int)native_charger_stats[15],
             (unsigned)__atomic_load_n(&gBattmgrMtbfSets, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gBattmgrMtbfTries, __ATOMIC_RELAXED),
             (int)__atomic_load_n(&gBattmgrMtbfResult, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gBattmgrMtbfVal, __ATOMIC_RELAXED),
             (int)native_charger_stats[2],
             (int)native_charger_stats[6],
             (int)native_charger_stats[4],
             (int)native_charger_stats[7],
             (unsigned)__atomic_load_n(&gBatNotified, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gBatSuppressed, __ATOMIC_RELAXED),
             (unsigned)__atomic_load_n(&gBatLastRefreshMs, __ATOMIC_RELAXED));
}

extern "C" int nuwa_chg_set_bypass_mode(uint32_t mode) {
    if (mode > 2u) return -22;
    __atomic_store_n(&gChgModeReq, mode, __ATOMIC_RELEASE);
    __atomic_add_fetch(&gChgCfgSeq, 1u, __ATOMIC_RELEASE);
    IOInterruptEventSource *ev = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (ev) ev->interruptOccurred(nullptr, nullptr, 0);
    return 0;
}
extern "C" int nuwa_chg_set_limit_soc(uint32_t lim) {
    if (lim != 0u && (lim < 60u || lim > 95u)) return -22;
    __atomic_store_n(&gChgLimitReq, lim, __ATOMIC_RELEASE);
    __atomic_add_fetch(&gChgCfgSeq, 1u, __ATOMIC_RELEASE);
    IOInterruptEventSource *ev = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (ev) ev->interruptOccurred(nullptr, nullptr, 0);
    return 0;
}
extern "C" int nuwa_chg_set_bypass_floor(uint32_t flr) {
    if (flr < NUWA_BYPASS_FLOOR_MIN || flr > NUWA_SMART_CHG_MAX_SOC) return -22;
    __atomic_store_n(&gChgFloorReq, flr, __ATOMIC_RELEASE);
    __atomic_add_fetch(&gChgCfgSeq, 1u, __ATOMIC_RELEASE);
    IOInterruptEventSource *ev = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (ev) ev->interruptOccurred(nullptr, nullptr, 0);
    return 0;
}
extern "C" void nuwa_battery_prepare_reboot(void) {
    if (!__atomic_load_n(&gChgDiagAct, __ATOMIC_RELAXED) &&
        !__atomic_load_n(&gChgDiagBsAct, __ATOMIC_RELAXED) &&
        !__atomic_load_n(&gChgDiagScLim, __ATOMIC_RELAXED)) return;
    __atomic_store_n(&gChgRebootDone, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&gChgRebootReq, 1u, __ATOMIC_RELEASE);
    IOInterruptEventSource *ev = __atomic_load_n(&gKeyboardInbox, __ATOMIC_ACQUIRE);
    if (ev) ev->interruptOccurred(nullptr, nullptr, 0);
    for (unsigned i = 0; i < 50u && !__atomic_load_n(&gChgRebootDone, __ATOMIC_ACQUIRE); ++i) {
        IOSleep(5);
    }
}
extern "C" void nuwa_chg_ctrl_row(char *buf, size_t cap) {
    if (!buf || !cap) return;
    static const char *const kModes[] = {"off", "man", "auto"};
    static const char *const kRsns[] = {"none", "manual", "auto_game", "limit", "low_soc", "unplug", "screen_off", "low_pwr", "off"};
    const uint32_t mode = __atomic_load_n(&gChgDiagMode, __ATOMIC_RELAXED);
    const uint32_t rsn = __atomic_load_n(&gChgDiagReason, __ATOMIC_RELAXED);
    const uint32_t flr = __atomic_load_n(&gChgDiagFloor, __ATOMIC_RELAXED);
    const uint32_t exit_flr = flr > (NUWA_BYPASS_FLOOR_MIN + NUWA_BYPASS_HYST_PCT) ? flr - NUWA_BYPASS_HYST_PCT : NUWA_BYPASS_FLOOR_MIN;
    snprintf(buf, cap,
             "CHG mode=%u(%s) act=%u rsn=%s lim=%u flr=%u/%u sc=%u(%u%%,rb=0x%x) bs=%u(rb=%u) susp=%u wr=%u/%u flt=%u/%u ent=%u/%u",
             mode, mode < 3u ? kModes[mode] : "?",
             __atomic_load_n(&gChgDiagAct, __ATOMIC_RELAXED),
             rsn < 9u ? kRsns[rsn] : "?",
             __atomic_load_n(&gChgDiagLimit, __ATOMIC_RELAXED),
             flr, exit_flr,
             __atomic_load_n(&gChgDiagScMode, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagScLim, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagScRb, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagBsAct, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagBsRb, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagSusp, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagWrOk, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagWrErr, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagScFlt, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagBsFlt, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagEnt, __ATOMIC_RELAXED),
             __atomic_load_n(&gChgDiagEx, __ATOMIC_RELAXED));
}

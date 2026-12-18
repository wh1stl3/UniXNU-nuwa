// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "NuwaBattery.h"

#if !defined(NUWA_BATTERY_HOST_TEST)
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <libkern/c++/OSMetaClass.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "../adsp/NuwaAdsp.h"
#include "../audio/NuwaSpeaker.h"
#include "../wifi/NuwaWifi.h"
#include "../camera/NuwaCamera.h"
#include "../baseband/NuwaBaseband.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
void nuwa_battery_static_init(void) __asm__("__GLOBAL__sub_I_NuwaBattery.cpp");
void clock_set_calendar_microtime(clock_sec_t secs, clock_usec_t microsecs);
void nuwa_haptics_probe(void) __attribute__((weak_import));
void nuwa_bluetooth_start(void) __attribute__((weak_import));
void nuwa_flash_probe(void) __attribute__((weak_import));
void nuwa_rtc_persist_start(void) __attribute__((weak_import));
void nuwa_sleep_probe(void) __attribute__((weak_import));
void nuwa_video_probe(void) __attribute__((weak_import));
int32_t nuwa_usb_vbus_state(void) __attribute__((weak_import));
volatile uint32_t nuwa_rtc_raw = 0;
volatile int32_t nuwa_rtc_status = -1;
}
#else
static void nuwa_battery_static_init(void) {
  nuwa_host_on_static_init();
}
extern "C" int32_t nuwa_usb_vbus_state(void);
#endif

namespace {

NuwaBattery *gNuwaBattery = nullptr;
bool gMetaClassRegistered = false;

inline bool spanContains32(uint64_t span, uint32_t offset) {
  return (offset & 3U) == 0U && static_cast<uint64_t>(offset) <= span - 4ULL;
}

inline uint32_t rawMmioRead32(volatile uint8_t *base, uint32_t offset) {
  volatile uint32_t *reg =
      reinterpret_cast<volatile uint32_t *>(base + offset);
  uint32_t value = *reg;
#if !defined(NUWA_BATTERY_HOST_TEST)
  __asm__ volatile("dmb ld" ::: "memory");
#endif
  return value;
}

inline void rawMmioWrite32(volatile uint8_t *base, uint32_t offset,
                           uint32_t value) {
  volatile uint32_t *reg =
      reinterpret_cast<volatile uint32_t *>(base + offset);
#if !defined(NUWA_BATTERY_HOST_TEST)
  __asm__ volatile("dmb st" ::: "memory");
#endif
  *reg = value;
}

}  // namespace

OSDefineMetaClassAndStructors(NuwaBattery, IOPMPowerSource)

bool NuwaBattery::init(void) {
  if (!IOPMPowerSource::init()) {
    return false;
  }

  workLoop_ = nullptr;
  timer_ = nullptr;
  coreMem_ = nullptr;
  coreMap_ = nullptr;
  coreVirt_ = nullptr;
  obsMem_ = nullptr;
  obsMap_ = nullptr;
  obsVirt_ = nullptr;
  designCapacityKey_ = nullptr;
  appleRawMaxCapacityKey_ = nullptr;
  appleRawCurrentCapacityKey_ = nullptr;
  nominalChargeCapacityKey_ = nullptr;
  appleRawExternalConnectedKey_ = nullptr;
  instantAmperageKey_ = nullptr;
  fullyChargedKey_ = nullptr;
  temperatureKey_ = nullptr;
  modelSym_ = nullptr;

  transport_ = NuwaSpmiTransport::defaults();
  pollingActive_ = false;
  lastReadValid_ = false;
  lastExternalConnected_ = false;
  pollCount_ = 0U;
  usbinReadSuccessCount_ = 0U;
  usbinReadFailureCount_ = 0U;

  if (!initSymbols()) {
    return false;
  }

  return true;
}

void NuwaBattery::free(void) {
  pollingActive_ = false;
  if (timer_) {
    timer_->cancelTimeout();
    timer_->disable();
    if (workLoop_) {
      workLoop_->removeEventSource(timer_);
    }
    OSSafeReleaseNULL(timer_);
  }
  OSSafeReleaseNULL(workLoop_);
  releaseMmio();
  releaseSymbols();

  if (gNuwaBattery == this) {
    gNuwaBattery = nullptr;
  }

  IOPMPowerSource::free();
}

bool NuwaBattery::start(IOService *provider) {
  if (!IOPMPowerSource::start(provider)) {
    return false;
  }

  workLoop_ = IOWorkLoop::workLoop();
  if (!workLoop_) {
    IOPMPowerSource::stop(provider);
    return false;
  }

  timer_ = IOTimerEventSource::timerEventSource(this, &NuwaBattery::timerFired);
  if (!timer_) {
    OSSafeReleaseNULL(workLoop_);
    IOPMPowerSource::stop(provider);
    return false;
  }

  if (workLoop_->addEventSource(timer_) != kIOReturnSuccess) {
    OSSafeReleaseNULL(timer_);
    OSSafeReleaseNULL(workLoop_);
    IOPMPowerSource::stop(provider);
    return false;
  }

  if (!transport_.readByte && !transport_.mmioRead32 && !transport_.mmioWrite32) {
    (void)initMmio();
    transport_.ctx = this;
    transport_.mmioRead32 = &NuwaBattery::kernelMmioRead32;
    transport_.mmioWrite32 = &NuwaBattery::kernelMmioWrite32;
  }

#if !defined(NUWA_BATTERY_HOST_TEST)
  // Sync XNU wall clock from PMK8550 SPMI RTC (SID 0, 0x6100, PPID 0x061, RTC_READ 0x6148..0x614B).
  if (transport_.mmioRead32 && transport_.mmioWrite32) {
    constexpr uint16_t kPmk8550RtcPpid = 0x061U;
    uint16_t rtcApid = 0U;
    bool foundRtc = false;
    for (uint32_t apid = 0U; apid < NuwaPower::kSpmiMaxApids; ++apid) {
      uint32_t mapWord = 0U;
      if (!mmioRead32Safe(NuwaPower::kSpmiCoreBase,
                          NuwaPower::kSpmiCoreApidMapBase + 4U * apid, &mapWord)) {
        break;
      }
      if (mapWord != 0U && NuwaPower::spmiExtractApidPpid(mapWord) == kPmk8550RtcPpid) {
        rtcApid = static_cast<uint16_t>(apid);
        foundRtc = true;
        break;
      }
    }
    if (!foundRtc) {
      __atomic_store_n(&nuwa_rtc_status, -2, __ATOMIC_RELEASE);
    } else {
      auto readRtcByte = [&](uint16_t addr, uint8_t *outB) -> bool {
        const uint64_t chOff64 = NuwaPower::spmiObserverChannelOffset(transport_.ee, rtcApid);
        if (chOff64 + NuwaPower::kSpmiRegRdata0 + 4ULL > NuwaPower::kSpmiObserverSize) return false;
        const uint32_t chOff = static_cast<uint32_t>(chOff64);
        const uint32_t cmd = NuwaPower::spmiFormatReadCmd(NuwaPower::kSpmiOpExtReadL, addr, 0U);
        if (!mmioWrite32Safe(NuwaPower::kSpmiObserverBase, chOff + NuwaPower::kSpmiRegCmd, cmd)) return false;
        const uint32_t budget = transport_.pollBudget ? transport_.pollBudget : NuwaPower::kSpmiDefaultPollBudget;
        for (uint32_t attempt = 0U; attempt < budget; ++attempt) {
          uint32_t st = 0U;
          if (!mmioRead32Safe(NuwaPower::kSpmiObserverBase, chOff + NuwaPower::kSpmiRegStatus, &st)) return false;
          if (st & NuwaPower::kSpmiStatusDone) {
            if (st & NuwaPower::kSpmiStatusErrorMask) return false;
            uint32_t rdata = 0U;
            if (!mmioRead32Safe(NuwaPower::kSpmiObserverBase, chOff + NuwaPower::kSpmiRegRdata0, &rdata)) return false;
            *outB = static_cast<uint8_t>(rdata & 0xFFU);
            return true;
          }
        }
        return false;
      };
      auto readRtcSecs = [&](uint32_t *outSecs) -> bool {
        uint8_t b[4] = {};
        for (uint16_t i = 0U; i < 4U; ++i) {
          if (!readRtcByte(static_cast<uint16_t>(0x6148U + i), &b[i])) return false;
        }
        *outSecs = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
                   (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
        return true;
      };
      uint32_t s1 = 0U, s2 = 0U;
      bool ok = false;
      for (unsigned tries = 0U; tries < 4U; ++tries) {
        if (readRtcSecs(&s1) && readRtcSecs(&s2) && s1 == s2) {
          ok = true;
          break;
        }
      }
      if (!ok) {
        __atomic_store_n(&nuwa_rtc_status, -3, __ATOMIC_RELEASE);
      } else {
        __atomic_store_n(&nuwa_rtc_raw, s1, __ATOMIC_RELEASE);
        // PMK8550 RTC on SM8550 counts monotonic seconds since battery power-on
        // (calibrated 2026-12-17 03:37+08:00: unix 1797449820 - raw 32332 = 1797417488).
        constexpr uint64_t kRtcEpochBase = 1797417488ULL;
        if (s1 > 1577836800U) {  // Already Unix epoch (> 2020-01-01 UTC)
          clock_set_calendar_microtime(static_cast<clock_sec_t>(s1), 0);
          __atomic_store_n(&nuwa_rtc_status, 0, __ATOMIC_RELEASE);
        } else if (s1 > 0U) {
          clock_set_calendar_microtime(static_cast<clock_sec_t>(kRtcEpochBase + static_cast<uint64_t>(s1)), 0);
          __atomic_store_n(&nuwa_rtc_status, 2, __ATOMIC_RELEASE);
        } else {
          __atomic_store_n(&nuwa_rtc_status, 1, __ATOMIC_RELEASE);
        }
      }
    }
  }
#endif

  applyStaticParameters();
  pollingActive_ = true;
  pollOnce();

  timer_->enable();
  (void)timer_->setTimeoutMS(NuwaPower::kPollIntervalMs);
  return true;
}

void NuwaBattery::stop(IOService *provider) {
  pollingActive_ = false;
  if (timer_) {
    timer_->cancelTimeout();
    timer_->disable();
    if (workLoop_) {
      workLoop_->removeEventSource(timer_);
    }
    OSSafeReleaseNULL(timer_);
  }
  OSSafeReleaseNULL(workLoop_);
  releaseMmio();

  if (gNuwaBattery == this) {
    gNuwaBattery = nullptr;
  }

  IOPMPowerSource::stop(provider);
}

IOWorkLoop *NuwaBattery::getWorkLoop(void) const {
  return workLoop_;
}

void NuwaBattery::setTransport(const NuwaSpmiTransport &transport) {
  transport_ = transport;
  if (transport_.pollBudget == 0U) {
    transport_.pollBudget = NuwaPower::kSpmiDefaultPollBudget;
  }
}

const NuwaSpmiTransport &NuwaBattery::transport(void) const {
  return transport_;
}

bool NuwaBattery::isPollingActive(void) const {
  return pollingActive_;
}

bool NuwaBattery::isMmioMapped(void) const {
  return obsMap_ != nullptr && obsVirt_ != nullptr;
}

bool NuwaBattery::lastReadValid(void) const {
  return lastReadValid_;
}

uint32_t NuwaBattery::pollCount(void) const {
  return pollCount_;
}

uint32_t NuwaBattery::usbinReadSuccessCount(void) const {
  return usbinReadSuccessCount_;
}

uint32_t NuwaBattery::usbinReadFailureCount(void) const {
  return usbinReadFailureCount_;
}

void NuwaBattery::timerFired(OSObject *owner, IOTimerEventSource *sender) {
  NuwaBattery *self = OSDynamicCast(NuwaBattery, owner);
  if (!self || !self->pollingActive_) {
    return;
  }
  self->pollOnce();
  if (sender && self->pollingActive_) {
    (void)sender->setTimeoutMS(NuwaPower::kPollIntervalMs);
  }
}

bool NuwaBattery::kernelMmioRead32(void *ctx, uint64_t physBase,
                                   uint32_t offset, uint32_t *outVal) {
  NuwaBattery *self = static_cast<NuwaBattery *>(ctx);
  if (!self || !outVal) {
    return false;
  }
  if (physBase == NuwaPower::kSpmiObserverBase) {
    if (!self->obsMap_ || !self->obsVirt_ ||
        !spanContains32(NuwaPower::kSpmiObserverSize, offset)) {
      return false;
    }
    *outVal = rawMmioRead32(self->obsVirt_, offset);
    return true;
  }
  if (physBase == NuwaPower::kSpmiCoreBase) {
    if (!self->coreMap_ || !self->coreVirt_ ||
        !spanContains32(NuwaPower::kSpmiCoreSize, offset)) {
      return false;
    }
    *outVal = rawMmioRead32(self->coreVirt_, offset);
    return true;
  }
  return false;
}

bool NuwaBattery::kernelMmioWrite32(void *ctx, uint64_t physBase,
                                    uint32_t offset, uint32_t val) {
  NuwaBattery *self = static_cast<NuwaBattery *>(ctx);
  if (!self) {
    return false;
  }
  if (physBase == NuwaPower::kSpmiObserverBase) {
    if (!self->obsMap_ || !self->obsVirt_ ||
        !spanContains32(NuwaPower::kSpmiObserverSize, offset)) {
      return false;
    }
    rawMmioWrite32(self->obsVirt_, offset, val);
    return true;
  }
  if (physBase == NuwaPower::kSpmiCoreBase) {
    if (!self->coreMap_ || !self->coreVirt_ ||
        !spanContains32(NuwaPower::kSpmiCoreSize, offset)) {
      return false;
    }
    rawMmioWrite32(self->coreVirt_, offset, val);
    return true;
  }
  return false;
}

bool NuwaBattery::initSymbols(void) {
  designCapacityKey_ = OSSymbol::withCString(kIOPMPSDesignCapacityKey);
  appleRawMaxCapacityKey_ = OSSymbol::withCString("AppleRawMaxCapacity");
  appleRawCurrentCapacityKey_ = OSSymbol::withCString("AppleRawCurrentCapacity");
  nominalChargeCapacityKey_ = OSSymbol::withCString("NominalChargeCapacity");
  appleRawExternalConnectedKey_ = OSSymbol::withCString("AppleRawExternalConnected");
  instantAmperageKey_ = OSSymbol::withCString("InstantAmperage");
  fullyChargedKey_ = OSSymbol::withCString("FullyCharged");
  temperatureKey_ = OSSymbol::withCString(kIOPMPSBatteryTemperatureKey);
  modelSym_ = OSSymbol::withCString(NuwaPower::kModelName);
  return designCapacityKey_ && appleRawMaxCapacityKey_ &&
         appleRawCurrentCapacityKey_ && nominalChargeCapacityKey_ &&
         appleRawExternalConnectedKey_ && instantAmperageKey_ &&
         fullyChargedKey_ && temperatureKey_ && modelSym_;
}

void NuwaBattery::releaseSymbols(void) {
  OSSafeReleaseNULL(designCapacityKey_);
  OSSafeReleaseNULL(appleRawMaxCapacityKey_);
  OSSafeReleaseNULL(appleRawCurrentCapacityKey_);
  OSSafeReleaseNULL(nominalChargeCapacityKey_);
  OSSafeReleaseNULL(appleRawExternalConnectedKey_);
  OSSafeReleaseNULL(instantAmperageKey_);
  OSSafeReleaseNULL(fullyChargedKey_);
  OSSafeReleaseNULL(temperatureKey_);
  OSSafeReleaseNULL(modelSym_);
}

bool NuwaBattery::initMmio(void) {
  obsMem_ = IODeviceMemory::withRange(NuwaPower::kSpmiObserverBase,
                                      NuwaPower::kSpmiObserverSize);
  if (!obsMem_) {
    return false;
  }
  obsMap_ = obsMem_->map(kIOMapAnywhere | kIOMapInhibitCache);
  if (!obsMap_) {
    OSSafeReleaseNULL(obsMem_);
    return false;
  }
  IOVirtualAddress obsVa = obsMap_->getVirtualAddress();
  if (!obsVa || obsMap_->getLength() < NuwaPower::kSpmiObserverSize) {
    releaseMmio();
    return false;
  }
  obsVirt_ = reinterpret_cast<volatile uint8_t *>(obsVa);

  coreMem_ = IODeviceMemory::withRange(NuwaPower::kSpmiCoreBase,
                                       NuwaPower::kSpmiCoreSize);
  if (coreMem_) {
    coreMap_ = coreMem_->map(kIOMapAnywhere | kIOMapInhibitCache);
    if (coreMap_) {
      IOVirtualAddress coreVa = coreMap_->getVirtualAddress();
      if (coreVa && coreMap_->getLength() >= NuwaPower::kSpmiCoreSize) {
        coreVirt_ = reinterpret_cast<volatile uint8_t *>(coreVa);
      } else {
        OSSafeReleaseNULL(coreMap_);
        OSSafeReleaseNULL(coreMem_);
      }
    } else {
      OSSafeReleaseNULL(coreMem_);
    }
  }
  return true;
}

void NuwaBattery::releaseMmio(void) {
  obsVirt_ = nullptr;
  OSSafeReleaseNULL(obsMap_);
  OSSafeReleaseNULL(obsMem_);
  coreVirt_ = nullptr;
  OSSafeReleaseNULL(coreMap_);
  OSSafeReleaseNULL(coreMem_);
}

bool NuwaBattery::setNumberProperty(const OSSymbol *key, uint32_t value) {
  if (!key) {
    return false;
  }
  OSNumber *num = OSNumber::withNumber(value, 32);
  if (!num) {
    return false;
  }
  setPSProperty(key, num);
  num->release();
  return true;
}

bool NuwaBattery::setSignedProperty(const OSSymbol *key, int32_t value) {
  if (!key) {
    return false;
  }
  OSNumber *num = OSNumber::withNumber(static_cast<uint64_t>(static_cast<int64_t>(value)), 64);
  if (!num) {
    return false;
  }
  setPSProperty(key, num);
  num->release();
  return true;
}

void NuwaBattery::setBoolProperty(const OSSymbol *key, bool value) {
  if (!key) {
    return;
  }
  setPSProperty(key, value ? kOSBooleanTrue : kOSBooleanFalse);
}

void NuwaBattery::applyStaticParameters(void) {
  const uint32_t voltageMv =
      NuwaPower::clampVoltageMv(NuwaPower::kNominalVoltageMv);
  const uint32_t rawCurrentMah =
      (NuwaPower::kRawMaxCapacityMah *
       NuwaPower::kDefaultCurrentCapacityPercent) /
      NuwaPower::kMaxCapacityPercent;

  setBatteryInstalled(true);
  setAtWarnLevel(false);
  setAtCriticalLevel(false);
  setMaxCapacity(NuwaPower::kMaxCapacityPercent);
  setCurrentCapacity(NuwaPower::kDefaultCurrentCapacityPercent);
  setVoltage(voltageMv);
  setAmperage(0);
  setCycleCount(0U);
  if (modelSym_) {
    setModel(const_cast<OSSymbol *>(modelSym_));
  }
  (void)setNumberProperty(designCapacityKey_, NuwaPower::kDesignCapacityMah);
  (void)setNumberProperty(appleRawMaxCapacityKey_,
                          NuwaPower::kRawMaxCapacityMah);
  (void)setNumberProperty(nominalChargeCapacityKey_,
                          NuwaPower::kRawMaxCapacityMah);
  (void)setNumberProperty(appleRawCurrentCapacityKey_, rawCurrentMah);
  (void)setSignedProperty(instantAmperageKey_, 0);
  setBoolProperty(fullyChargedKey_, false);
  (void)setNumberProperty(temperatureKey_, NuwaPower::kNominalTemperatureDk);
  applyExternalPowerState(false);
}

void NuwaBattery::applyExternalPowerState(bool externalConnected) {
  lastExternalConnected_ = externalConnected;
  setExternalConnected(externalConnected);
  setExternalChargeCapable(externalConnected);
  setBoolProperty(appleRawExternalConnectedKey_, externalConnected);
  setIsCharging(externalConnected);
}

bool NuwaBattery::mmioRead32Safe(uint64_t physBase, uint32_t offset,
                                 uint32_t *outVal) {
  if (!transport_.mmioRead32 || !outVal) {
    return false;
  }
  return transport_.mmioRead32(transport_.ctx, physBase, offset, outVal);
}

bool NuwaBattery::mmioWrite32Safe(uint64_t physBase, uint32_t offset,
                                  uint32_t val) {
  if (!transport_.mmioWrite32) {
    return false;
  }
  return transport_.mmioWrite32(transport_.ctx, physBase, offset, val);
}

bool NuwaBattery::resolveApid(uint16_t ppid, uint16_t *outApid) {
  if (!outApid) {
    return false;
  }
  if (transport_.apidValid && transport_.apid < NuwaPower::kSpmiMaxApids) {
    *outApid = transport_.apid;
    return true;
  }
  for (uint32_t apid = 0U; apid < NuwaPower::kSpmiMaxApids; ++apid) {
    uint32_t mapWord = 0U;
    const uint32_t offset = NuwaPower::kSpmiCoreApidMapBase + 4U * apid;
    if (!mmioRead32Safe(NuwaPower::kSpmiCoreBase, offset, &mapWord)) {
      return false;
    }
    if (mapWord == 0U) {
      continue;
    }
    if (NuwaPower::spmiExtractApidPpid(mapWord) == ppid) {
      transport_.apid = static_cast<uint16_t>(apid);
      transport_.apidValid = true;
      *outApid = transport_.apid;
      return true;
    }
  }
  return false;
}

extern "C" {
void nuwa_spmi_lock(void) __attribute__((weak_import));
void nuwa_spmi_unlock(void) __attribute__((weak_import));
}

bool NuwaBattery::spmiObserverReadByte(uint8_t sid, uint16_t addr,
                                       uint8_t *outByte) {
  if (!outByte || !transport_.mmioRead32 || !transport_.mmioWrite32) {
    return false;
  }
  struct SpmiGuard {
    SpmiGuard() { if (&nuwa_spmi_lock) nuwa_spmi_lock(); }
    ~SpmiGuard() { if (&nuwa_spmi_unlock) nuwa_spmi_unlock(); }
  } spmiGuard;
  const uint16_t ppid = NuwaPower::spmiMakePpid(sid, addr);
  uint16_t apid = 0U;
  if (!resolveApid(ppid, &apid)) {
    return false;
  }

  const uint64_t chOff64 =
      NuwaPower::spmiObserverChannelOffset(transport_.ee, apid);
  if (chOff64 + NuwaPower::kSpmiRegRdata0 + 4ULL >
      NuwaPower::kSpmiObserverSize) {
    return false;
  }
  const uint32_t chOff = static_cast<uint32_t>(chOff64);
  const uint32_t cmd =
      NuwaPower::spmiFormatReadCmd(NuwaPower::kSpmiOpExtReadL, addr, 0U);
  if (!mmioWrite32Safe(NuwaPower::kSpmiObserverBase,
                       chOff + NuwaPower::kSpmiRegCmd, cmd)) {
    return false;
  }

  const uint32_t budget =
      transport_.pollBudget ? transport_.pollBudget
                            : NuwaPower::kSpmiDefaultPollBudget;
  for (uint32_t attempt = 0U; attempt < budget; ++attempt) {
    uint32_t status = 0U;
    if (!mmioRead32Safe(NuwaPower::kSpmiObserverBase,
                        chOff + NuwaPower::kSpmiRegStatus, &status)) {
      return false;
    }
    if ((status & NuwaPower::kSpmiStatusErrorMask) != 0U) {
      return false;
    }
    if ((status & NuwaPower::kSpmiStatusDone) != 0U) {
      uint32_t rdata = 0U;
      if (!mmioRead32Safe(NuwaPower::kSpmiObserverBase,
                          chOff + NuwaPower::kSpmiRegRdata0, &rdata)) {
        return false;
      }
      *outByte = static_cast<uint8_t>(rdata & 0xFFU);
      return true;
    }
  }
  return false;
}

bool NuwaBattery::readUsbinPresent(bool *outPresent) {
  if (!outPresent) {
    return false;
  }
  uint8_t rtSts = 0U;
  bool ok = false;
  if (transport_.readByte) {
    ok = transport_.readByte(transport_.ctx, transport_.sid,
                             transport_.usbinRtStsAddr, &rtSts);
  } else {
    ok = spmiObserverReadByte(transport_.sid, transport_.usbinRtStsAddr,
                              &rtSts);
  }
  if (!ok) {
    return false;
  }
  *outPresent = (rtSts & transport_.usbinPluginMask) != 0U;
  return true;
}

void NuwaBattery::pollOnce(void) {
  ++pollCount_;
#if !defined(NUWA_BATTERY_HOST_TEST)
  NuwaBattmgrTelemetry t = {};
  if (nuwa_adsp_get_telemetry(&t)) {
    const uint32_t pct = t.capacityPct > 100U ? 100U : t.capacityPct;
    const int32_t appleMa = -t.currentMa;
    setCurrentCapacity(pct);
    setVoltage(NuwaPower::clampVoltageMv(t.voltageMv));
    // qcom_battmgr reports charging as negative mA and discharging as positive mA;
    // Apple IOPMPowerSource expects positive mA while charging and negative while discharging.
    setAmperage(appleMa);
    (void)setSignedProperty(instantAmperageKey_, appleMa);
    setAtWarnLevel(pct <= 20U);
    setAtCriticalLevel(pct <= 5U);
    (void)setNumberProperty(appleRawCurrentCapacityKey_,
                            (NuwaPower::kRawMaxCapacityMah * pct) / 100U);
    const int32_t dk = t.tempDeciC + 2732;
    (void)setNumberProperty(temperatureKey_, dk > 0 ? static_cast<uint32_t>(dk) : NuwaPower::kNominalTemperatureDk);
    const bool ext = (t.usbOnline != 0U);
    const bool full = (t.battStatus == 4U) || (pct >= 100U);
    const bool chg = (t.battStatus == 1U) || (ext && !full);
    lastExternalConnected_ = ext;
    setExternalConnected(ext);
    setExternalChargeCapable(ext);
    // powerd reads AppleRawExternalConnected to decide whether displayed capacity may rise while charging.
    setBoolProperty(appleRawExternalConnectedKey_, ext);
    setBoolProperty(fullyChargedKey_, full);
    setIsCharging(chg);
    lastReadValid_ = true;
    ++usbinReadSuccessCount_;
    updateStatus();
    return;
  }
#endif
#if !defined(NUWA_BATTERY_HOST_TEST)
  const bool hasUsbVbus = (&nuwa_usb_vbus_state != nullptr);
#else
  const bool hasUsbVbus = true;
#endif
  if (hasUsbVbus) {
    const int32_t vbus = nuwa_usb_vbus_state();
    if (vbus >= 0) {
      lastReadValid_ = true;
      ++usbinReadSuccessCount_;
      applyExternalPowerState(vbus != 0);
      if (settingsChangedSinceUpdate) {
        updateStatus();
      }
      return;
    }
  }
  bool externalConnected = lastExternalConnected_;
  if (readUsbinPresent(&externalConnected)) {
    lastReadValid_ = true;
    ++usbinReadSuccessCount_;
    applyExternalPowerState(externalConnected);
  } else {
    lastReadValid_ = false;
    ++usbinReadFailureCount_;
  }
  if (settingsChangedSinceUpdate) {
    updateStatus();
  }
}

extern "C" bool nuwa_battery_is_enabled(void) {
  unsigned enabled = 0U;
  return PE_parse_boot_argn("nuwa-battery", &enabled, sizeof(enabled)) &&
         enabled == 1U;
}

bool nuwa_battery_install_with_transport(const NuwaSpmiTransport *transport) {
  if (!nuwa_battery_is_enabled()) {
    return false;
  }
  if (gNuwaBattery) {
    return true;
  }

  IOService *resources = IOService::getResourceService();
  if (!resources) {
    return false;
  }

  if (!gMetaClassRegistered) {
#if !defined(NUWA_BATTERY_HOST_TEST)
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
#else
    void *handle = OSMetaClass::preModLoad("__kernel__");
#endif
    if (!handle) {
      return false;
    }
    nuwa_battery_static_init();
    if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
      return false;
    }
    gMetaClassRegistered = true;
  }

  NuwaBattery *battery = new NuwaBattery;
  if (!battery) {
    return false;
  }
  if (!battery->init()) {
    battery->release();
    return false;
  }
  if (transport) {
    battery->setTransport(*transport);
  }
  if (!battery->attach(resources)) {
    battery->release();
    return false;
  }
  if (!battery->start(resources)) {
    battery->detach(resources);
    battery->release();
    return false;
  }
#if !defined(NUWA_BATTERY_HOST_TEST)
  nuwa_adsp_start();
  nuwa_speaker_start();
  nuwa_wifi_start();
  if (&nuwa_haptics_probe != nullptr) nuwa_haptics_probe();
  if (&nuwa_bluetooth_start != nullptr) nuwa_bluetooth_start();
  if (&nuwa_flash_probe != nullptr) nuwa_flash_probe();
  if (&nuwa_rtc_persist_start != nullptr) nuwa_rtc_persist_start();
  if (&nuwa_sleep_probe != nullptr) nuwa_sleep_probe();
  if (&nuwa_video_probe != nullptr) nuwa_video_probe();
  nuwa_camera_start();
  nuwa_baseband_start();
#endif

  gNuwaBattery = battery;
  battery->registerService();
  // IOResources retains the attached service; drop the installer's creation ref.
  battery->release();
  return true;
}

extern "C" bool nuwa_battery_install(void) {
  return nuwa_battery_install_with_transport(nullptr);
}

NuwaBattery *nuwa_battery_active(void) {
  return gNuwaBattery;
}

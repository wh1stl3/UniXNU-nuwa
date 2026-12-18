// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef _NUWA_POWER_NUWA_BATTERY_H_
#define _NUWA_POWER_NUWA_BATTERY_H_

#if defined(NUWA_BATTERY_HOST_TEST)
#include <cstddef>
#include <cstdint>
#else
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOTypes.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/IOPMPowerSource.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSSymbol.h>
#include <stddef.h>
#include <stdint.h>
#endif

namespace NuwaPower {

// nuwa factory battery profile: M2_4820mah_120w
inline constexpr const char *kModelName = "M2_4820mah_120w";
inline constexpr uint32_t kDesignCapacityMah = 4820U;
inline constexpr uint32_t kRawMaxCapacityMah = 4820U;
inline constexpr uint32_t kMaxCapacityPercent = 100U;
inline constexpr uint32_t kDefaultCurrentCapacityPercent = 80U;
inline constexpr uint32_t kVoltageMinMv = 3350U;
inline constexpr uint32_t kVoltageMaxMv = 4480U;
inline constexpr uint32_t kNominalVoltageMv = 4000U;
inline constexpr uint32_t kNominalTemperatureDk = 2980U;
inline constexpr uint32_t kPollIntervalMs = 2000U;

// SM8550 SPMI PMIC Arbiter v7 (from nuwa live FDT qcom,spmi@c42d000)
inline constexpr uint64_t kSpmiCoreBase = 0x0C400000ULL;
inline constexpr uint64_t kSpmiCoreSize = 0x3000ULL;
inline constexpr uint32_t kSpmiCoreApidMapBase = 0x2000U;
inline constexpr uint64_t kSpmiObserverBase = 0x0C440000ULL;
inline constexpr uint64_t kSpmiObserverSize = 0x80000ULL;
inline constexpr uint32_t kSpmiEeApss = 0U;
inline constexpr uint32_t kSpmiEeStride = 0x8000U;
inline constexpr uint32_t kSpmiApidStride = 0x20U;
inline constexpr uint32_t kSpmiMaxApids = 1024U;

inline constexpr uint32_t kSpmiRegCmd = 0x00U;
inline constexpr uint32_t kSpmiRegConfig = 0x04U;
inline constexpr uint32_t kSpmiRegStatus = 0x08U;
inline constexpr uint32_t kSpmiRegRdata0 = 0x18U;

inline constexpr uint32_t kSpmiStatusDone = (1U << 0);
inline constexpr uint32_t kSpmiStatusFailure = (1U << 1);
inline constexpr uint32_t kSpmiStatusDenied = (1U << 2);
inline constexpr uint32_t kSpmiStatusDropped = (1U << 3);
inline constexpr uint32_t kSpmiStatusErrorMask =
    kSpmiStatusFailure | kSpmiStatusDenied | kSpmiStatusDropped;
inline constexpr uint8_t kSpmiOpExtReadL = 1U;
inline constexpr uint32_t kSpmiDefaultPollBudget = 256U;

// PM8550B (SID 7) USBIN status register
inline constexpr uint8_t kPm8550bSid = 7U;
inline constexpr uint16_t kPm8550bUsbinBase = 0x1300U;
inline constexpr uint16_t kPm8550bIntRtStsOffset = 0x10U;
inline constexpr uint16_t kPm8550bUsbinRtStsAddr =
    static_cast<uint16_t>(kPm8550bUsbinBase + kPm8550bIntRtStsOffset);
inline constexpr uint8_t kPm8550bUsbinPluginBit = (1U << 4);

inline constexpr uint32_t clampVoltageMv(uint32_t mv) {
  if (mv < kVoltageMinMv) return kVoltageMinMv;
  if (mv > kVoltageMaxMv) return kVoltageMaxMv;
  return mv;
}

inline constexpr uint16_t spmiMakePpid(uint8_t sid, uint16_t regAddr) {
  return static_cast<uint16_t>((static_cast<uint16_t>(sid & 0x0FU) << 8) |
                               ((regAddr >> 8) & 0xFFU));
}

inline constexpr uint16_t spmiExtractApidPpid(uint32_t apidMapWord) {
  return static_cast<uint16_t>((apidMapWord >> 8) & 0xFFFU);
}

inline constexpr uint32_t spmiFormatReadCmd(uint8_t opc, uint16_t regAddr,
                                            uint8_t bcMinus1) {
  return (static_cast<uint32_t>(opc & 0x1FU) << 27) |
         (static_cast<uint32_t>(regAddr & 0xFFU) << 4) |
         static_cast<uint32_t>(bcMinus1 & 0x07U);
}

inline constexpr uint64_t spmiObserverChannelOffset(uint32_t ee,
                                                    uint16_t apid) {
  return static_cast<uint64_t>(ee) * kSpmiEeStride +
         static_cast<uint64_t>(apid) * kSpmiApidStride;
}

}  // namespace NuwaPower

struct NuwaSpmiTransport {
  // Optional direct SPMI byte reader. When non-null, NuwaBattery calls this
  // instead of issuing raw MMIO transactions to the SPMI Observer window.
  bool (*readByte)(void *ctx, uint8_t sid, uint16_t addr, uint8_t *outByte);

  // Optional 32-bit MMIO accessors used by the SM8550 SPMI Observer path when
  // readByte is null. physBase is kSpmiCoreBase or kSpmiObserverBase.
  bool (*mmioRead32)(void *ctx, uint64_t physBase, uint32_t offset,
                    uint32_t *outVal);
  bool (*mmioWrite32)(void *ctx, uint64_t physBase, uint32_t offset,
                     uint32_t val);

  void *ctx;
  uint8_t sid;
  uint16_t usbinRtStsAddr;
  uint8_t usbinPluginMask;
  uint16_t apid;
  bool apidValid;
  uint32_t ee;
  uint32_t pollBudget;

  static NuwaSpmiTransport defaults() {
    NuwaSpmiTransport t{};
    t.readByte = nullptr;
    t.mmioRead32 = nullptr;
    t.mmioWrite32 = nullptr;
    t.ctx = nullptr;
    t.sid = NuwaPower::kPm8550bSid;
    t.usbinRtStsAddr = NuwaPower::kPm8550bUsbinRtStsAddr;
    t.usbinPluginMask = NuwaPower::kPm8550bUsbinPluginBit;
    t.apid = 0U;
    t.apidValid = false;
    t.ee = NuwaPower::kSpmiEeApss;
    t.pollBudget = NuwaPower::kSpmiDefaultPollBudget;
    return t;
  }
};

class NuwaBattery : public IOPMPowerSource {
  OSDeclareDefaultStructors(NuwaBattery)

public:
  bool init(void) override;
  void free(void) override;
  bool start(IOService *provider) override;
  void stop(IOService *provider) override;
  IOWorkLoop *getWorkLoop(void) const override;

  void setTransport(const NuwaSpmiTransport &transport);
  const NuwaSpmiTransport &transport(void) const;

  bool readUsbinPresent(bool *outPresent);
  void pollOnce(void);

  bool isPollingActive(void) const;
  bool isMmioMapped(void) const;
  bool lastReadValid(void) const;
  uint32_t pollCount(void) const;
  uint32_t usbinReadSuccessCount(void) const;
  uint32_t usbinReadFailureCount(void) const;

private:
  static void timerFired(OSObject *owner, IOTimerEventSource *sender);
  static bool kernelMmioRead32(void *ctx, uint64_t physBase, uint32_t offset,
                               uint32_t *outVal);
  static bool kernelMmioWrite32(void *ctx, uint64_t physBase, uint32_t offset,
                                uint32_t val);

  bool initSymbols(void);
  void releaseSymbols(void);
  bool initMmio(void);
  void releaseMmio(void);

  void applyStaticParameters(void);
  void applyExternalPowerState(bool externalConnected);
  bool setNumberProperty(const OSSymbol *key, uint32_t value);
  bool setSignedProperty(const OSSymbol *key, int32_t value);
  void setBoolProperty(const OSSymbol *key, bool value);

  bool mmioRead32Safe(uint64_t physBase, uint32_t offset, uint32_t *outVal);
  bool mmioWrite32Safe(uint64_t physBase, uint32_t offset, uint32_t val);
  bool resolveApid(uint16_t ppid, uint16_t *outApid);
  bool spmiObserverReadByte(uint8_t sid, uint16_t addr, uint8_t *outByte);

  IOWorkLoop *workLoop_;
  IOTimerEventSource *timer_;

  IODeviceMemory *coreMem_;
  IOMemoryMap *coreMap_;
  volatile uint8_t *coreVirt_;

  IODeviceMemory *obsMem_;
  IOMemoryMap *obsMap_;
  volatile uint8_t *obsVirt_;

  const OSSymbol *designCapacityKey_;
  const OSSymbol *appleRawMaxCapacityKey_;
  const OSSymbol *appleRawCurrentCapacityKey_;
  const OSSymbol *nominalChargeCapacityKey_;
  const OSSymbol *appleRawExternalConnectedKey_;
  const OSSymbol *instantAmperageKey_;
  const OSSymbol *fullyChargedKey_;
  const OSSymbol *temperatureKey_;
  const OSSymbol *modelSym_;

  NuwaSpmiTransport transport_;
  bool pollingActive_;
  bool lastReadValid_;
  bool lastExternalConnected_;
  uint32_t pollCount_;
  uint32_t usbinReadSuccessCount_;
  uint32_t usbinReadFailureCount_;
};

extern "C" {
bool nuwa_battery_is_enabled(void);
bool nuwa_battery_install(void);
}

bool nuwa_battery_install_with_transport(const NuwaSpmiTransport *transport);
NuwaBattery *nuwa_battery_active(void);

#endif  // _NUWA_POWER_NUWA_BATTERY_H_

// SPDX-License-Identifier: BSD-2-Clause-Patent
#define NUWA_BATTERY_HOST_TEST 1

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

// ---- Minimal XNU / IOKit / Libkern host mocks ----

using IOReturn = int;
using kern_return_t = int;
using IOOptionBits = uint32_t;
using IOByteCount = uint64_t;
using IOPhysicalAddress = uint64_t;
using IOPhysicalLength = uint64_t;
using IOVirtualAddress = uintptr_t;
using IODirection = uint32_t;
using IOMessage = uint32_t;

inline constexpr IOReturn kIOReturnSuccess = 0;
inline constexpr IOReturn kIOReturnError = -1;
inline constexpr kern_return_t kOSReturnSuccess = 0;

inline constexpr IODirection kIODirectionNone = 0x0U;
inline constexpr IOOptionBits kIOMapAnywhere = 0x00000001U;
inline constexpr IOOptionBits kIOMapInhibitCache = 0x00000100U;
inline constexpr IOMessage kIOPMMessageBatteryStatusHasChanged = 0xe0000110U;

#define kIOPMPSExternalConnectedKey "ExternalConnected"
#define kIOPMPSExternalChargeCapableKey "ExternalChargeCapable"
#define kIOPMPSBatteryInstalledKey "BatteryInstalled"
#define kIOPMPSIsChargingKey "IsCharging"
#define kIOPMPSAtWarnLevelKey "AtWarnLevel"
#define kIOPMPSAtCriticalLevelKey "AtCriticalLevel"
#define kIOPMPSCurrentCapacityKey "CurrentCapacity"
#define kIOPMPSMaxCapacityKey "MaxCapacity"
#define kIOPMPSDesignCapacityKey "DesignCapacity"
#define kIOPMPSTimeRemainingKey "TimeRemaining"
#define kIOPMPSAmperageKey "Amperage"
#define kIOPMPSVoltageKey "Voltage"
#define kIOPMPSCycleCountKey "CycleCount"
#define kIOPMPSModelKey "Model"
#define kIOPMPSBatteryTemperatureKey "Temperature"

class OSObject;
class OSSymbol;
class OSString;
class OSNumber;
class OSBoolean;
class OSDictionary;
class IOService;
class IOWorkLoop;
class IOTimerEventSource;
class IODeviceMemory;
class IOMemoryMap;

struct HostMockStats {
  uint32_t bootArgLookups = 0;
  uint32_t preModLoadCalls = 0;
  uint32_t staticInitCalls = 0;
  uint32_t postModLoadCalls = 0;
  uint32_t getResourceServiceCalls = 0;
  uint32_t workLoopsCreated = 0;
  uint32_t workLoopsFreed = 0;
  uint32_t timersCreated = 0;
  uint32_t timersFreed = 0;
  uint32_t mmioMapAttempts = 0;
  uint32_t liveOSObjects = 0;

  void resetCounters() {
    bootArgLookups = 0;
    preModLoadCalls = 0;
    staticInitCalls = 0;
    postModLoadCalls = 0;
    getResourceServiceCalls = 0;
    workLoopsCreated = 0;
    workLoopsFreed = 0;
    timersCreated = 0;
    timersFreed = 0;
    mmioMapAttempts = 0;
  }
};

static HostMockStats gStats;

static void nuwa_host_on_static_init() {
  ++gStats.staticInitCalls;
}

static bool gBootArgPresent = false;
static unsigned gBootArgValue = 0;
static int32_t gMockUsbVbusState = -1;
extern "C" int32_t nuwa_usb_vbus_state(void) { return gMockUsbVbusState; }

static bool PE_parse_boot_argn(const char *arg, void *dst, size_t maxArg) {
  ++gStats.bootArgLookups;
  if (!arg || !dst || maxArg < sizeof(unsigned)) {
    return false;
  }
  if (std::strcmp(arg, "nuwa-battery") == 0 && gBootArgPresent) {
    std::memcpy(dst, &gBootArgValue, sizeof(gBootArgValue));
    return true;
  }
  return false;
}

#define OSSafeReleaseNULL(inst) \
  do {                          \
    if (inst) {                 \
      (inst)->release();        \
      (inst) = nullptr;         \
    }                           \
  } while (false)

#define OSDynamicCast(type, inst) \
  ((inst) ? dynamic_cast<type *>(inst) : nullptr)

#define OSDeclareDefaultStructors(cls) \
  public:                              \
    static const void *metaMarker();

#define OSDefineMetaClassAndStructors(cls, superCls) \
  const void *cls::metaMarker() { return #cls; }

class OSObject {
public:
  OSObject() : retainCount_(1) { ++gStats.liveOSObjects; }
  virtual ~OSObject() { --gStats.liveOSObjects; }

  virtual bool init(void) { return true; }
  virtual void free(void) { delete this; }

  void retain(void) const { ++retainCount_; }
  void release(void) const {
    assert(retainCount_ > 0);
    if (--retainCount_ == 0) {
      const_cast<OSObject *>(this)->free();
    }
  }
  int getRetainCount(void) const { return retainCount_; }

  virtual bool isEqualTo(const OSObject *other) const { return this == other; }

private:
  mutable int retainCount_;
};

class OSMetaClass {
public:
  static void *preModLoad(const char *kmodName) {
    ++gStats.preModLoadCalls;
    return (kmodName && kmodName[0]) ? reinterpret_cast<void *>(0x1) : nullptr;
  }
  static kern_return_t postModLoad(void *handle) {
    ++gStats.postModLoadCalls;
    return handle ? kOSReturnSuccess : kIOReturnError;
  }
};

class OSBoolean : public OSObject {
public:
  explicit OSBoolean(bool val) : value_(val) {}
  bool isTrue() const { return value_; }
  bool isEqualTo(const OSObject *other) const override {
    const auto *b = dynamic_cast<const OSBoolean *>(other);
    return b && b->value_ == value_;
  }

private:
  bool value_;
};

static OSBoolean gOSBooleanTrueObj(true);
static OSBoolean gOSBooleanFalseObj(false);
#define kOSBooleanTrue (&gOSBooleanTrueObj)
#define kOSBooleanFalse (&gOSBooleanFalseObj)

class OSSymbol : public OSObject {
public:
  static const OSSymbol *withCString(const char *str) {
    if (!str) return nullptr;
    return new OSSymbol(str);
  }
  const char *getCStringNoCopy() const { return value_.c_str(); }
  bool isEqualTo(const OSObject *other) const override {
    const auto *s = dynamic_cast<const OSSymbol *>(other);
    return s && s->value_ == value_;
  }

private:
  explicit OSSymbol(const char *str) : value_(str) {}
  std::string value_;
};

class OSNumber : public OSObject {
public:
  static OSNumber *withNumber(unsigned long long val, unsigned int bits) {
    return new OSNumber(val, bits);
  }
  uint32_t unsigned32BitValue() const {
    return static_cast<uint32_t>(value_);
  }
  uint64_t unsigned64BitValue() const { return value_; }
  bool isEqualTo(const OSObject *other) const override {
    const auto *n = dynamic_cast<const OSNumber *>(other);
    return n && n->value_ == value_;
  }

private:
  OSNumber(unsigned long long val, unsigned int bits)
      : value_(val), bits_(bits) {
    (void)bits_;
  }
  uint64_t value_;
  unsigned int bits_;
};

class OSDictionary : public OSObject {
public:
  static OSDictionary *withCapacity(unsigned int cap) {
    (void)cap;
    return new OSDictionary();
  }
  ~OSDictionary() override {
    for (auto &kv : entries_) {
      if (kv.second) kv.second->release();
    }
  }
  void setObject(const OSSymbol *key, OSObject *val) {
    if (!key || !val) return;
    const std::string k = key->getCStringNoCopy();
    auto it = entries_.find(k);
    if (it != entries_.end()) {
      if (it->second) it->second->release();
      it->second = val;
    } else {
      entries_.emplace(k, val);
    }
    val->retain();
  }
  OSObject *getObject(const OSSymbol *key) const {
    if (!key) return nullptr;
    return getObject(key->getCStringNoCopy());
  }
  OSObject *getObject(const char *key) const {
    if (!key) return nullptr;
    auto it = entries_.find(key);
    return it == entries_.end() ? nullptr : it->second;
  }
  template <typename Fn>
  void forEach(Fn &&fn) const {
    for (const auto &kv : entries_) {
      fn(kv.first, kv.second);
    }
  }

private:
  std::unordered_map<std::string, OSObject *> entries_;
};

class IOWorkLoop : public OSObject {
public:
  static IOWorkLoop *workLoop() {
    ++gStats.workLoopsCreated;
    return new IOWorkLoop();
  }
  ~IOWorkLoop() override { ++gStats.workLoopsFreed; }

  IOReturn addEventSource(IOTimerEventSource *es) {
    if (!es) return kIOReturnError;
    eventSources_.push_back(es);
    return kIOReturnSuccess;
  }
  IOReturn removeEventSource(IOTimerEventSource *es) {
    for (auto it = eventSources_.begin(); it != eventSources_.end(); ++it) {
      if (*it == es) {
        eventSources_.erase(it);
        return kIOReturnSuccess;
      }
    }
    return kIOReturnError;
  }
  size_t eventSourceCount() const { return eventSources_.size(); }
  IOTimerEventSource *eventSourceAt(size_t idx) const {
    return idx < eventSources_.size() ? eventSources_[idx] : nullptr;
  }

private:
  std::vector<IOTimerEventSource *> eventSources_;
};

class IOTimerEventSource : public OSObject {
public:
  using Action = void (*)(OSObject *owner, IOTimerEventSource *sender);

  static IOTimerEventSource *timerEventSource(OSObject *owner, Action action) {
    if (!owner || !action) return nullptr;
    ++gStats.timersCreated;
    return new IOTimerEventSource(owner, action);
  }
  ~IOTimerEventSource() override { ++gStats.timersFreed; }

  void enable() { enabled_ = true; }
  void disable() { enabled_ = false; }
  void cancelTimeout() { timeoutPending_ = false; }
  IOReturn setTimeoutMS(uint32_t ms) {
    lastTimeoutMs_ = ms;
    timeoutPending_ = enabled_;
    return kIOReturnSuccess;
  }

  void fireForTest() {
    if (enabled_ && action_) {
      timeoutPending_ = false;
      action_(owner_, this);
    }
  }

  bool isEnabled() const { return enabled_; }
  bool isTimeoutPending() const { return timeoutPending_; }
  uint32_t lastTimeoutMs() const { return lastTimeoutMs_; }

private:
  IOTimerEventSource(OSObject *owner, Action action)
      : owner_(owner), action_(action) {}
  OSObject *owner_;
  Action action_;
  bool enabled_ = false;
  bool timeoutPending_ = false;
  uint32_t lastTimeoutMs_ = 0;
};

struct MockMmioState {
  bool mapped = false;
  std::vector<uint8_t> coreBytes;
  std::vector<uint8_t> obsBytes;
};

static MockMmioState gMockMmio;

class IOMemoryMap : public OSObject {
public:
  IOMemoryMap(uint8_t *ptr, uint64_t len) : ptr_(ptr), len_(len) {}
  IOVirtualAddress getVirtualAddress() const {
    return reinterpret_cast<IOVirtualAddress>(ptr_);
  }
  IOByteCount getLength() const { return len_; }

private:
  uint8_t *ptr_;
  uint64_t len_;
};

class IODeviceMemory : public OSObject {
public:
  static IODeviceMemory *withRange(IOPhysicalAddress start,
                                   IOPhysicalLength length) {
    ++gStats.mmioMapAttempts;
    if (!gMockMmio.mapped) {
      return nullptr;
    }
    if (start == 0x0C440000ULL && length <= gMockMmio.obsBytes.size()) {
      return new IODeviceMemory(gMockMmio.obsBytes.data(), length);
    }
    if (start == 0x0C400000ULL && length <= gMockMmio.coreBytes.size()) {
      return new IODeviceMemory(gMockMmio.coreBytes.data(), length);
    }
    return nullptr;
  }

  IOMemoryMap *map(IOOptionBits options) {
    (void)options;
    return new IOMemoryMap(ptr_, len_);
  }

private:
  IODeviceMemory(uint8_t *ptr, uint64_t len) : ptr_(ptr), len_(len) {}
  uint8_t *ptr_;
  uint64_t len_;
};

static IOService *gMockResourceService = nullptr;

class IOService : public OSObject {
public:
  IOService() : registryProps_(OSDictionary::withCapacity(16)) {}
  ~IOService() override {
    for (IOService *c : children_) {
      if (c) c->release();
    }
    if (registryProps_) registryProps_->release();
  }

  static IOService *getResourceService(void) {
    ++gStats.getResourceServiceCalls;
    return gMockResourceService;
  }

  virtual bool start(IOService *provider) {
    provider_ = provider;
    started_ = true;
    return true;
  }
  virtual void stop(IOService *provider) {
    (void)provider;
    started_ = false;
  }
  virtual IOWorkLoop *getWorkLoop(void) const { return nullptr; }

  bool attach(IOService *provider) {
    if (!provider) return false;
    provider_ = provider;
    provider->children_.push_back(this);
    this->retain();
    return true;
  }
  void detach(IOService *provider) {
    if (!provider) return;
    for (auto it = provider->children_.begin(); it != provider->children_.end();
         ++it) {
      if (*it == this) {
        provider->children_.erase(it);
        if (provider_ == provider) provider_ = nullptr;
        this->release();
        return;
      }
    }
  }

  void registerService() { registered_ = true; }
  bool isRegistered() const { return registered_; }
  bool isStarted() const { return started_; }
  IOService *getProvider() const { return provider_; }

  bool setProperty(const OSSymbol *key, OSObject *val) {
    if (!registryProps_ || !key || !val) return false;
    registryProps_->setObject(key, val);
    return true;
  }
  OSObject *getRegistryProperty(const char *key) const {
    return registryProps_ ? registryProps_->getObject(key) : nullptr;
  }

  void messageClients(IOMessage msg) { lastMessage_ = msg; ++messageCount_; }

  const std::vector<IOService *> &children() const { return children_; }
  uint32_t messageCount() const { return messageCount_; }
  IOMessage lastMessage() const { return lastMessage_; }

private:
  IOService *provider_ = nullptr;
  OSDictionary *registryProps_;
  std::vector<IOService *> children_;
  bool started_ = false;
  bool registered_ = false;
  uint32_t messageCount_ = 0;
  IOMessage lastMessage_ = 0;
};

class IOPMPowerSource : public IOService {
public:
  virtual bool init(void) override {
    if (!IOService::init()) return false;
    properties = OSDictionary::withCapacity(16);
    if (!properties) return false;
    externalConnectedKey = OSSymbol::withCString(kIOPMPSExternalConnectedKey);
    externalChargeCapableKey =
        OSSymbol::withCString(kIOPMPSExternalChargeCapableKey);
    batteryInstalledKey = OSSymbol::withCString(kIOPMPSBatteryInstalledKey);
    chargingKey = OSSymbol::withCString(kIOPMPSIsChargingKey);
    warnLevelKey = OSSymbol::withCString(kIOPMPSAtWarnLevelKey);
    criticalLevelKey = OSSymbol::withCString(kIOPMPSAtCriticalLevelKey);
    currentCapacityKey = OSSymbol::withCString(kIOPMPSCurrentCapacityKey);
    maxCapacityKey = OSSymbol::withCString(kIOPMPSMaxCapacityKey);
    timeRemainingKey = OSSymbol::withCString(kIOPMPSTimeRemainingKey);
    amperageKey = OSSymbol::withCString(kIOPMPSAmperageKey);
    voltageKey = OSSymbol::withCString(kIOPMPSVoltageKey);
    cycleCountKey = OSSymbol::withCString(kIOPMPSCycleCountKey);
    modelKey = OSSymbol::withCString(kIOPMPSModelKey);
    return externalConnectedKey && externalChargeCapableKey &&
           batteryInstalledKey && chargingKey && warnLevelKey &&
           criticalLevelKey && currentCapacityKey && maxCapacityKey &&
           timeRemainingKey && amperageKey && voltageKey && cycleCountKey &&
           modelKey;
  }

  virtual void free(void) override {
    OSSafeReleaseNULL(properties);
    OSSafeReleaseNULL(externalConnectedKey);
    OSSafeReleaseNULL(externalChargeCapableKey);
    OSSafeReleaseNULL(batteryInstalledKey);
    OSSafeReleaseNULL(chargingKey);
    OSSafeReleaseNULL(warnLevelKey);
    OSSafeReleaseNULL(criticalLevelKey);
    OSSafeReleaseNULL(currentCapacityKey);
    OSSafeReleaseNULL(maxCapacityKey);
    OSSafeReleaseNULL(timeRemainingKey);
    OSSafeReleaseNULL(amperageKey);
    OSSafeReleaseNULL(voltageKey);
    OSSafeReleaseNULL(cycleCountKey);
    OSSafeReleaseNULL(modelKey);
    IOService::free();
  }

  virtual void updateStatus(void) {
    ++updateStatusTotalCalls_;
    if (!settingsChangedSinceUpdate) {
      return;
    }
    ++updateStatusPublishedCalls_;
    properties->forEach([this](const std::string &key, OSObject *val) {
      const OSSymbol *sym = OSSymbol::withCString(key.c_str());
      if (sym) {
        setProperty(sym, val);
        sym->release();
      }
    });
    settingsChangedSinceUpdate = false;
    messageClients(kIOPMMessageBatteryStatusHasChanged);
  }

  bool externalConnected(void) const {
    return properties->getObject(externalConnectedKey) == kOSBooleanTrue;
  }
  bool externalChargeCapable(void) const {
    return properties->getObject(externalChargeCapableKey) == kOSBooleanTrue;
  }
  bool batteryInstalled(void) const {
    return properties->getObject(batteryInstalledKey) == kOSBooleanTrue;
  }
  bool isCharging(void) const {
    return properties->getObject(chargingKey) == kOSBooleanTrue;
  }
  bool atWarnLevel(void) const {
    return properties->getObject(warnLevelKey) == kOSBooleanTrue;
  }
  bool atCriticalLevel(void) const {
    return properties->getObject(criticalLevelKey) == kOSBooleanTrue;
  }
  unsigned int currentCapacity(void) const {
    auto *n = OSDynamicCast(OSNumber, properties->getObject(currentCapacityKey));
    return n ? n->unsigned32BitValue() : 0U;
  }
  unsigned int maxCapacity(void) const {
    auto *n = OSDynamicCast(OSNumber, properties->getObject(maxCapacityKey));
    return n ? n->unsigned32BitValue() : 0U;
  }
  unsigned int voltage(void) const {
    auto *n = OSDynamicCast(OSNumber, properties->getObject(voltageKey));
    return n ? n->unsigned32BitValue() : 0U;
  }
  OSSymbol *model(void) const {
    return OSDynamicCast(OSSymbol, properties->getObject(modelKey));
  }
  OSObject *getPSProperty(const OSSymbol *sym) const {
    return sym ? properties->getObject(sym) : nullptr;
  }

  uint32_t updateStatusTotalCalls() const { return updateStatusTotalCalls_; }
  uint32_t updateStatusPublishedCalls() const {
    return updateStatusPublishedCalls_;
  }

protected:
  void setPSProperty(const OSSymbol *key, OSObject *val) {
    if (!key || !val) return;
    if (OSObject *lastVal = properties->getObject(key)) {
      if (!val->isEqualTo(lastVal)) {
        settingsChangedSinceUpdate = true;
      }
    } else {
      settingsChangedSinceUpdate = true;
    }
    properties->setObject(key, val);
  }

  void setExternalConnected(bool b) {
    setPSProperty(externalConnectedKey, b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setExternalChargeCapable(bool b) {
    setPSProperty(externalChargeCapableKey,
                  b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setBatteryInstalled(bool b) {
    setPSProperty(batteryInstalledKey, b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setIsCharging(bool b) {
    setPSProperty(chargingKey, b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setAtWarnLevel(bool b) {
    setPSProperty(warnLevelKey, b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setAtCriticalLevel(bool b) {
    setPSProperty(criticalLevelKey, b ? kOSBooleanTrue : kOSBooleanFalse);
  }
  void setCurrentCapacity(unsigned int val) {
    OSNumber *n = OSNumber::withNumber(val, 32);
    setPSProperty(currentCapacityKey, n);
    n->release();
  }
  void setMaxCapacity(unsigned int val) {
    OSNumber *n = OSNumber::withNumber(val, 32);
    setPSProperty(maxCapacityKey, n);
    n->release();
  }
  void setAmperage(int val) {
    OSNumber *n = OSNumber::withNumber(static_cast<unsigned int>(val), 32);
    setPSProperty(amperageKey, n);
    n->release();
  }
  void setVoltage(unsigned int val) {
    OSNumber *n = OSNumber::withNumber(val, 32);
    setPSProperty(voltageKey, n);
    n->release();
  }
  void setCycleCount(unsigned int val) {
    OSNumber *n = OSNumber::withNumber(val, 32);
    setPSProperty(cycleCountKey, n);
    n->release();
  }
  void setModel(OSSymbol *s) { setPSProperty(modelKey, s); }

  bool settingsChangedSinceUpdate = false;
  OSDictionary *properties = nullptr;

  const OSSymbol *externalConnectedKey = nullptr;
  const OSSymbol *externalChargeCapableKey = nullptr;
  const OSSymbol *batteryInstalledKey = nullptr;
  const OSSymbol *chargingKey = nullptr;
  const OSSymbol *warnLevelKey = nullptr;
  const OSSymbol *criticalLevelKey = nullptr;
  const OSSymbol *currentCapacityKey = nullptr;
  const OSSymbol *maxCapacityKey = nullptr;
  const OSSymbol *timeRemainingKey = nullptr;
  const OSSymbol *amperageKey = nullptr;
  const OSSymbol *voltageKey = nullptr;
  const OSSymbol *cycleCountKey = nullptr;
  const OSSymbol *modelKey = nullptr;

private:
  uint32_t updateStatusTotalCalls_ = 0;
  uint32_t updateStatusPublishedCalls_ = 0;
};

#include "../package/power/NuwaBattery.cpp"

// ---- Test Helpers ----

static uint32_t readRegistryU32(const IOService *svc, const char *key) {
  auto *num = OSDynamicCast(OSNumber, svc->getRegistryProperty(key));
  assert(num != nullptr);
  return num->unsigned32BitValue();
}

static bool readRegistryBool(const IOService *svc, const char *key) {
  auto *b = OSDynamicCast(OSBoolean, svc->getRegistryProperty(key));
  assert(b != nullptr);
  return b->isTrue();
}

static const char *readRegistrySymbol(const IOService *svc, const char *key) {
  auto *sym = OSDynamicCast(OSSymbol, svc->getRegistryProperty(key));
  assert(sym != nullptr);
  return sym->getCStringNoCopy();
}

static void assertFactoryParametersPublished(const NuwaBattery *bat) {
  assert(bat->batteryInstalled() == true);
  assert(bat->maxCapacity() == 100U);
  assert(bat->currentCapacity() == 80U);
  assert(bat->voltage() == 4000U);
  assert(bat->voltage() >= NuwaPower::kVoltageMinMv &&
         bat->voltage() <= NuwaPower::kVoltageMaxMv);
  assert(bat->model() != nullptr &&
         std::strcmp(bat->model()->getCStringNoCopy(), "M2_4820mah_120w") == 0);

  assert(readRegistryBool(bat, kIOPMPSBatteryInstalledKey) == true);
  assert(readRegistryU32(bat, kIOPMPSDesignCapacityKey) == 4820U);
  assert(readRegistryU32(bat, "AppleRawMaxCapacity") == 4820U);
  assert(readRegistryU32(bat, "AppleRawCurrentCapacity") == 3856U);
  assert(readRegistryU32(bat, kIOPMPSMaxCapacityKey) == 100U);
  assert(readRegistryU32(bat, kIOPMPSCurrentCapacityKey) == 80U);
  assert(readRegistryU32(bat, kIOPMPSVoltageKey) == 4000U);
  assert(readRegistryU32(bat, kIOPMPSBatteryTemperatureKey) == 2980U);
  assert(std::strcmp(readRegistrySymbol(bat, kIOPMPSModelKey),
                     "M2_4820mah_120w") == 0);
}

static IOTimerEventSource *findTimerOnBattery(const NuwaBattery *bat) {
  assert(bat != nullptr);
  IOWorkLoop *wl = bat->getWorkLoop();
  assert(wl != nullptr);
  assert(wl->eventSourceCount() == 1U);
  IOTimerEventSource *timer = wl->eventSourceAt(0);
  assert(timer != nullptr);
  return timer;
}

static void teardownBattery(IOService *resources, NuwaBattery *bat) {
  assert(resources != nullptr && bat != nullptr);
  bat->stop(resources);
  bat->detach(resources);
  assert(resources->children().empty());
  assert(nuwa_battery_active() == nullptr);
}

static uint32_t readLe32(const std::vector<uint8_t> &buf, size_t offset) {
  assert(offset + 4U <= buf.size());
  uint32_t val = 0U;
  std::memcpy(&val, buf.data() + offset, sizeof(val));
  return val;
}

static void writeLe32(std::vector<uint8_t> &buf, size_t offset, uint32_t val) {
  assert(offset + 4U <= buf.size());
  std::memcpy(buf.data() + offset, &val, sizeof(val));
}

// ---- Test 1: Boot-arg gating (nuwa-battery=1) ----

static void testBootArgGating(uint32_t baselineLiveObjects) {
  gStats.resetCounters();
  gMockMmio = MockMmioState{};

  // Case A: boot-arg completely absent -> 0 side effects.
  gBootArgPresent = false;
  gBootArgValue = 0U;
  assert(!nuwa_battery_is_enabled());
  assert(!nuwa_battery_install());
  assert(nuwa_battery_active() == nullptr);
  assert(gStats.bootArgLookups == 2U);
  assert(gStats.preModLoadCalls == 0U);
  assert(gStats.staticInitCalls == 0U);
  assert(gStats.postModLoadCalls == 0U);
  assert(gStats.getResourceServiceCalls == 0U);
  assert(gStats.workLoopsCreated == 0U);
  assert(gStats.timersCreated == 0U);
  assert(gStats.mmioMapAttempts == 0U);
  assert(gMockResourceService->children().empty());
  assert(gStats.liveOSObjects == baselineLiveObjects);

  // Case B: nuwa-battery=0 -> 0 side effects.
  gBootArgPresent = true;
  gBootArgValue = 0U;
  assert(!nuwa_battery_install());
  assert(nuwa_battery_active() == nullptr);
  assert(gStats.preModLoadCalls == 0U);
  assert(gStats.getResourceServiceCalls == 0U);
  assert(gStats.mmioMapAttempts == 0U);

  // Case C: nuwa-battery=2 (must be strictly 1) -> 0 side effects.
  gBootArgValue = 2U;
  assert(!nuwa_battery_install());
  assert(nuwa_battery_active() == nullptr);
  assert(gStats.preModLoadCalls == 0U);
  assert(gStats.getResourceServiceCalls == 0U);
  assert(gStats.workLoopsCreated == 0U);
  assert(gStats.timersCreated == 0U);
  assert(gStats.liveOSObjects == baselineLiveObjects);

  std::printf("[PASS] testBootArgGating\n");
}

// ---- Test 2: Unmapped MMIO safety + M2_4820mah_120w factory parameters ----

static void testUnmappedMmioAndFactoryParams(uint32_t baselineLiveObjects) {
  assert(NuwaPower::clampVoltageMv(3000U) == 3350U);
  assert(NuwaPower::clampVoltageMv(4000U) == 4000U);
  assert(NuwaPower::clampVoltageMv(5000U) == 4480U);

  gStats.resetCounters();
  gMockMmio = MockMmioState{};
  gMockMmio.mapped = false;
  gBootArgPresent = true;
  gBootArgValue = 1U;

  assert(nuwa_battery_is_enabled());
  assert(nuwa_battery_install());

  NuwaBattery *bat = nuwa_battery_active();
  assert(bat != nullptr);
  assert(bat->isStarted());
  assert(bat->isRegistered());
  assert(bat->getProvider() == gMockResourceService);
  assert(gMockResourceService->children().size() == 1U);
  assert(gStats.preModLoadCalls == 1U);
  assert(gStats.staticInitCalls == 1U);
  assert(gStats.postModLoadCalls == 1U);
  assert(gStats.mmioMapAttempts == 1U);  // 0x0C440000 failed early -> returns cleanly
  assert(!bat->isMmioMapped());
  assert(bat->isPollingActive());

  // Initial poll in start() saw unmapped MMIO safely without crashing.
  assert(bat->pollCount() == 1U);
  assert(!bat->lastReadValid());
  assert(bat->usbinReadFailureCount() == 1U);
  assert(bat->usbinReadSuccessCount() == 0U);
  assert(bat->updateStatusTotalCalls() == 1U);
  assert(bat->updateStatusPublishedCalls() == 1U);
  assert(bat->messageCount() == 1U);
  assert(bat->lastMessage() == kIOPMMessageBatteryStatusHasChanged);

  assertFactoryParametersPublished(bat);
  assert(!bat->externalConnected());
  assert(!bat->externalChargeCapable());
  assert(!bat->isCharging());

  IOTimerEventSource *timer = findTimerOnBattery(bat);
  assert(timer->isEnabled());
  assert(timer->isTimeoutPending());
  assert(timer->lastTimeoutMs() == NuwaPower::kPollIntervalMs);

  // Two more timer ticks with unmapped MMIO remain safe and do not spam
  // updateStatus() when nothing changed.
  timer->fireForTest();
  assert(timer->isTimeoutPending());
  timer->fireForTest();
  assert(bat->pollCount() == 3U);
  assert(bat->usbinReadFailureCount() == 3U);
  assert(bat->usbinReadSuccessCount() == 0U);
  assert(!bat->lastReadValid());
  assert(bat->updateStatusPublishedCalls() == 1U);

  teardownBattery(gMockResourceService, bat);
  assert(gStats.workLoopsFreed == gStats.workLoopsCreated);
  assert(gStats.timersFreed == gStats.timersCreated);
  assert(gStats.liveOSObjects == baselineLiveObjects);

  std::printf("[PASS] testUnmappedMmioAndFactoryParams\n");
}

// ---- Test 3: Injectable SPMI readByte plug / unplug / transient error ----

struct MockSpmiCallbackCtx {
  uint8_t nextRtSts = 0x00U;
  bool failReads = false;
  uint32_t readCalls = 0U;
  uint8_t lastSid = 0U;
  uint16_t lastAddr = 0U;
};

static bool mockSpmiReadByte(void *ctx, uint8_t sid, uint16_t addr,
                             uint8_t *outByte) {
  auto *c = static_cast<MockSpmiCallbackCtx *>(ctx);
  ++c->readCalls;
  c->lastSid = sid;
  c->lastAddr = addr;
  if (c->failReads) {
    return false;
  }
  *outByte = c->nextRtSts;
  return true;
}

static void testSpmiReadCallbackPlugUnplug(uint32_t baselineLiveObjects) {
  gStats.resetCounters();
  gBootArgPresent = true;
  gBootArgValue = 1U;

  MockSpmiCallbackCtx spmiCtx;
  spmiCtx.nextRtSts = 0x00U;  // Initially unplugged.

  NuwaSpmiTransport transport = NuwaSpmiTransport::defaults();
  transport.readByte = &mockSpmiReadByte;
  transport.ctx = &spmiCtx;

  assert(nuwa_battery_install_with_transport(&transport));
  // Idempotent second install returns true without duplicating service.
  assert(nuwa_battery_install_with_transport(&transport));
  assert(gMockResourceService->children().size() == 1U);
  // MetaClass was already registered in Test 2 -> no duplicate registration.
  assert(gStats.preModLoadCalls == 0U);
  assert(gStats.staticInitCalls == 0U);
  assert(gStats.postModLoadCalls == 0U);
  // Custom readByte skips raw kernel MMIO mapping.
  assert(gStats.mmioMapAttempts == 0U);

  NuwaBattery *bat = nuwa_battery_active();
  assert(bat != nullptr);
  IOTimerEventSource *timer = findTimerOnBattery(bat);

  assert(spmiCtx.readCalls == 1U);
  assert(spmiCtx.lastSid == NuwaPower::kPm8550bSid);
  assert(spmiCtx.lastAddr == NuwaPower::kPm8550bUsbinRtStsAddr);
  assert(bat->lastReadValid());
  assert(bat->usbinReadSuccessCount() == 1U);
  assert(!bat->externalConnected());
  assert(!bat->externalChargeCapable());
  assert(!bat->isCharging());
  assert(bat->updateStatusPublishedCalls() == 1U);
  assert(bat->messageCount() == 1U);

  // Steady-state unplugged tick -> no updateStatus() broadcast.
  timer->fireForTest();
  assert(bat->pollCount() == 2U);
  assert(bat->usbinReadSuccessCount() == 2U);
  assert(bat->updateStatusPublishedCalls() == 1U);
  assert(bat->messageCount() == 1U);

  // Plug in USB-C (PM8550B USBIN INT_RT_STS bit 4 set, plus unrelated bits).
  spmiCtx.nextRtSts = static_cast<uint8_t>(NuwaPower::kPm8550bUsbinPluginBit | 0x03U);
  timer->fireForTest();
  assert(bat->pollCount() == 3U);
  assert(bat->lastReadValid());
  assert(bat->externalConnected());
  assert(bat->externalChargeCapable());
  assert(bat->isCharging());
  assert(readRegistryBool(bat, kIOPMPSExternalConnectedKey));
  assert(readRegistryBool(bat, kIOPMPSExternalChargeCapableKey));
  assert(readRegistryBool(bat, kIOPMPSIsChargingKey));
  assert(bat->updateStatusPublishedCalls() == 2U);
  assert(bat->messageCount() == 2U);

  // Steady-state plugged -> no redundant updateStatus() broadcast.
  spmiCtx.nextRtSts = 0x90U;  // Bit 4 still set.
  timer->fireForTest();
  assert(bat->pollCount() == 4U);
  assert(bat->externalConnected());
  assert(bat->updateStatusPublishedCalls() == 2U);

  // Transient SPMI read failure preserves last known plugged state.
  spmiCtx.failReads = true;
  timer->fireForTest();
  assert(bat->pollCount() == 5U);
  assert(!bat->lastReadValid());
  assert(bat->usbinReadFailureCount() == 1U);
  assert(bat->externalConnected());
  assert(bat->updateStatusPublishedCalls() == 2U);

  // Unplug USB-C once reads recover.
  spmiCtx.failReads = false;
  spmiCtx.nextRtSts = 0x05U;  // Bit 4 clear.
  timer->fireForTest();
  assert(bat->pollCount() == 6U);
  assert(bat->lastReadValid());
  assert(bat->usbinReadSuccessCount() == 5U);
  assert(!bat->externalConnected());
  assert(!bat->externalChargeCapable());
  assert(!bat->isCharging());
  assert(!readRegistryBool(bat, kIOPMPSExternalConnectedKey));
  assert(bat->updateStatusPublishedCalls() == 3U);
  assert(bat->messageCount() == 3U);

  teardownBattery(gMockResourceService, bat);
  assert(gStats.liveOSObjects == baselineLiveObjects);

  std::printf("[PASS] testSpmiReadCallbackPlugUnplug\n");
}

// ---- Test 4: SM8550 SPMI PMIC Arbiter v7 MMIO callback state machine ----

struct MockSpmiV7MmioCtx {
  static constexpr uint16_t kTestApid = 42U;
  static constexpr uint32_t kTestEe = 0U;

  uint32_t coreReads = 0U;
  uint32_t cmdWrites = 0U;
  uint32_t statusPolls = 0U;
  uint32_t rdataReads = 0U;
  uint32_t lastCmd = 0U;
  uint32_t pollsBeforeDone = 2U;
  uint32_t currentPollStep = 0U;
  uint32_t statusErrorMask = 0U;
  uint8_t rtStsValue = 0x00U;
  bool exposeApid = true;
};

static bool mockSpmiV7MmioRead32(void *ctx, uint64_t physBase, uint32_t offset,
                                uint32_t *outVal) {
  auto *c = static_cast<MockSpmiV7MmioCtx *>(ctx);
  if (physBase == NuwaPower::kSpmiCoreBase) {
    ++c->coreReads;
    if (offset < NuwaPower::kSpmiCoreApidMapBase) {
      return false;
    }
    const uint32_t apid = (offset - NuwaPower::kSpmiCoreApidMapBase) / 4U;
    if (c->exposeApid && apid == MockSpmiV7MmioCtx::kTestApid) {
      const uint16_t ppid = NuwaPower::spmiMakePpid(
          NuwaPower::kPm8550bSid, NuwaPower::kPm8550bUsbinRtStsAddr);
      *outVal = (static_cast<uint32_t>(ppid) << 8) | 0x01U;
    } else if (apid == 3U) {
      *outVal = (0x109U << 8) | 0x01U;  // Unrelated peripheral.
    } else {
      *outVal = 0U;
    }
    return true;
  }

  if (physBase == NuwaPower::kSpmiObserverBase) {
    const uint32_t expectedChOff = static_cast<uint32_t>(
        NuwaPower::spmiObserverChannelOffset(c->kTestEe, c->kTestApid));
    if (offset == expectedChOff + NuwaPower::kSpmiRegStatus) {
      ++c->statusPolls;
      ++c->currentPollStep;
      if (c->statusErrorMask != 0U) {
        *outVal = c->statusErrorMask;
      } else if (c->currentPollStep >= c->pollsBeforeDone) {
        *outVal = NuwaPower::kSpmiStatusDone;
      } else {
        *outVal = 0U;  // Busy on first poll attempt(s).
      }
      return true;
    }
    if (offset == expectedChOff + NuwaPower::kSpmiRegRdata0) {
      ++c->rdataReads;
      *outVal = static_cast<uint32_t>(c->rtStsValue);
      return true;
    }
  }
  return false;
}

static bool mockSpmiV7MmioWrite32(void *ctx, uint64_t physBase, uint32_t offset,
                                 uint32_t val) {
  auto *c = static_cast<MockSpmiV7MmioCtx *>(ctx);
  if (physBase != NuwaPower::kSpmiObserverBase) {
    return false;
  }
  const uint32_t expectedChOff = static_cast<uint32_t>(
      NuwaPower::spmiObserverChannelOffset(c->kTestEe, c->kTestApid));
  if (offset != expectedChOff + NuwaPower::kSpmiRegCmd) {
    return false;
  }
  ++c->cmdWrites;
  c->lastCmd = val;
  c->currentPollStep = 0U;
  return true;
}

static void testSpmiObserverV7MmioStateMachine(uint32_t baselineLiveObjects) {
  gStats.resetCounters();
  gBootArgPresent = true;
  gBootArgValue = 1U;

  MockSpmiV7MmioCtx mmioCtx;
  mmioCtx.rtStsValue = NuwaPower::kPm8550bUsbinPluginBit;

  NuwaSpmiTransport transport = NuwaSpmiTransport::defaults();
  transport.mmioRead32 = &mockSpmiV7MmioRead32;
  transport.mmioWrite32 = &mockSpmiV7MmioWrite32;
  transport.ctx = &mmioCtx;
  transport.pollBudget = 4U;

  assert(nuwa_battery_install_with_transport(&transport));
  NuwaBattery *bat = nuwa_battery_active();
  assert(bat != nullptr);
  IOTimerEventSource *timer = findTimerOnBattery(bat);

  // APID table scanned once (slots 0..42 => 43 reads) and cached in transport_.
  assert(mmioCtx.coreReads == MockSpmiV7MmioCtx::kTestApid + 1U);
  assert(bat->transport().apidValid);
  assert(bat->transport().apid == MockSpmiV7MmioCtx::kTestApid);
  assert(mmioCtx.cmdWrites == 1U);
  assert(mmioCtx.lastCmd ==
         NuwaPower::spmiFormatReadCmd(NuwaPower::kSpmiOpExtReadL,
                                      NuwaPower::kPm8550bUsbinRtStsAddr, 0U));
  assert(mmioCtx.statusPolls == 2U);  // Busy then DONE.
  assert(mmioCtx.rdataReads == 1U);
  assert(bat->lastReadValid());
  assert(bat->externalConnected());
  assert(bat->updateStatusPublishedCalls() == 1U);

  // Second poll reuses cached APID without re-scanning SPMI_CORE, observes unplug.
  mmioCtx.rtStsValue = 0x00U;
  timer->fireForTest();
  assert(mmioCtx.coreReads == MockSpmiV7MmioCtx::kTestApid + 1U);
  assert(mmioCtx.cmdWrites == 2U);
  assert(!bat->externalConnected());
  assert(bat->updateStatusPublishedCalls() == 2U);

  // SPMI bus failure bit sets failure count and does not modify state.
  mmioCtx.statusErrorMask = NuwaPower::kSpmiStatusFailure;
  timer->fireForTest();
  assert(!bat->lastReadValid());
  assert(bat->usbinReadFailureCount() == 1U);
  assert(bat->updateStatusPublishedCalls() == 2U);

  // Poll timeout within pollBudget also fails safely without hanging.
  mmioCtx.statusErrorMask = 0U;
  mmioCtx.pollsBeforeDone = 100U;  // Exceeds pollBudget (4).
  timer->fireForTest();
  assert(!bat->lastReadValid());
  assert(bat->usbinReadFailureCount() == 2U);

  teardownBattery(gMockResourceService, bat);
  assert(gStats.liveOSObjects == baselineLiveObjects);

  std::printf("[PASS] testSpmiObserverV7MmioStateMachine\n");
}

// ---- Test 5: Kernel IODeviceMemory::withRange mapped MMIO path ----

static void testKernelMappedMmioPath(uint32_t baselineLiveObjects) {
  gStats.resetCounters();
  gBootArgPresent = true;
  gBootArgValue = 1U;

  constexpr uint16_t kTestApid = 7U;
  gMockMmio = MockMmioState{};
  gMockMmio.mapped = true;
  gMockMmio.coreBytes.assign(NuwaPower::kSpmiCoreSize, 0U);
  gMockMmio.obsBytes.assign(NuwaPower::kSpmiObserverSize, 0U);

  const uint16_t ppid = NuwaPower::spmiMakePpid(
      NuwaPower::kPm8550bSid, NuwaPower::kPm8550bUsbinRtStsAddr);
  writeLe32(gMockMmio.coreBytes,
            NuwaPower::kSpmiCoreApidMapBase + 4U * kTestApid,
            (static_cast<uint32_t>(ppid) << 8) | 0x01U);

  const size_t chOff = static_cast<size_t>(
      NuwaPower::spmiObserverChannelOffset(NuwaPower::kSpmiEeApss, kTestApid));
  writeLe32(gMockMmio.obsBytes, chOff + NuwaPower::kSpmiRegStatus,
            NuwaPower::kSpmiStatusDone);
  writeLe32(gMockMmio.obsBytes, chOff + NuwaPower::kSpmiRegRdata0,
            NuwaPower::kPm8550bUsbinPluginBit);

  // Install with default nullptr transport -> exercises initMmio() + raw pointers.
  assert(nuwa_battery_install());
  NuwaBattery *bat = nuwa_battery_active();
  assert(bat != nullptr);
  assert(bat->isMmioMapped());
  assert(gStats.mmioMapAttempts == 2U);
  assert(bat->lastReadValid());
  assert(bat->externalConnected());
  assert(readRegistryBool(bat, kIOPMPSExternalConnectedKey));

  // Verify the CMD word written by kernelMmioWrite32 landed in the observer window.
  assert(readLe32(gMockMmio.obsBytes, chOff + NuwaPower::kSpmiRegCmd) ==
         NuwaPower::spmiFormatReadCmd(NuwaPower::kSpmiOpExtReadL,
                                      NuwaPower::kPm8550bUsbinRtStsAddr, 0U));

  // Toggle RDATA0 in mapped backing buffer and tick timer -> unplug detected.
  writeLe32(gMockMmio.obsBytes, chOff + NuwaPower::kSpmiRegRdata0, 0x00U);
  IOTimerEventSource *timer = findTimerOnBattery(bat);
  timer->fireForTest();
  assert(bat->lastReadValid());
  assert(!bat->externalConnected());
  assert(!readRegistryBool(bat, kIOPMPSExternalConnectedKey));
  assert(bat->updateStatusPublishedCalls() == 2U);

  teardownBattery(gMockResourceService, bat);
  assert(gStats.liveOSObjects == baselineLiveObjects);

  std::printf("[PASS] testKernelMappedMmioPath\n");
}

static void testUsbVbusEarlyFallbackBeforeAdsp(uint32_t baselineLiveObjects) {
  gStats.resetCounters();
  gBootArgPresent = true;
  gBootArgValue = 1;
  gMockUsbVbusState = 1; // Plugged in before ADSP st=5

  NuwaSpmiTransport t = NuwaSpmiTransport::defaults();
  t.readByte = [](void *, uint8_t, uint16_t, uint8_t *) -> bool { return false; };
  assert(nuwa_battery_install_with_transport(&t));
  NuwaBattery *bat = gNuwaBattery;
  assert(bat != nullptr);
  assert(bat->lastReadValid());
  assert(bat->externalConnected());
  assert(readRegistryBool(bat, kIOPMPSExternalConnectedKey));
  assert(readRegistryBool(bat, "AppleRawExternalConnected"));
  assert(readRegistryBool(bat, kIOPMPSIsChargingKey));

  // Unplug while ADSP still not ready -> immediately clears charging state
  gMockUsbVbusState = 0;
  IOTimerEventSource *timer = findTimerOnBattery(bat);
  timer->fireForTest();
  assert(bat->lastReadValid());
  assert(!bat->externalConnected());
  assert(!readRegistryBool(bat, kIOPMPSExternalConnectedKey));
  assert(!readRegistryBool(bat, "AppleRawExternalConnected"));
  assert(!readRegistryBool(bat, kIOPMPSIsChargingKey));

  gMockUsbVbusState = -1;
  teardownBattery(gMockResourceService, bat);
  assert(gStats.liveOSObjects == baselineLiveObjects);
  std::printf("[PASS] testUsbVbusEarlyFallbackBeforeAdsp\n");
}

int main() {
  IOService *resources = new IOService();
  gMockResourceService = resources;
  const uint32_t baselineLiveObjects = gStats.liveOSObjects;

  testBootArgGating(baselineLiveObjects);
  testUnmappedMmioAndFactoryParams(baselineLiveObjects);
  testSpmiReadCallbackPlugUnplug(baselineLiveObjects);
  testSpmiObserverV7MmioStateMachine(baselineLiveObjects);
  testKernelMappedMmioPath(baselineLiveObjects);
  testUsbVbusEarlyFallbackBeforeAdsp(baselineLiveObjects);

  gMockResourceService = nullptr;
  resources->release();
  // Two immortal kOSBooleanTrue / kOSBooleanFalse globals remain.
  assert(gStats.liveOSObjects == 2U);

  std::printf("ALL NuwaBattery host tests PASSED (6/6)\n");
  return 0;
}

/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Minimal IOHIDDevice bridge for nuwa SSC sensors (accel, gyro, orientation, ALS, TCS3720 proximity).
 * Adapted from pubglite55-UniXNU-nuwa@378b806 (package/NuwaSensorHid.cpp, BSD-2-Clause-Patent).
 *
 * Security / isolation guarantees:
 * - Only replaces the IOHIDEventDriver vptr of THIS sensor child device after full
 *   220-slot 22G100 PAC qualification (qualifyDriver). Never touches NativeHidInput touch driver.
 * - Proximity reports IOHIDEvent type 14 with NEAR=0x0440 / FAR=0x0000 and forwards
 *   DetectionMode setProperties writes into nuwa_sensors_set_prox_mode() / copyEvent
 *   into nuwa_sensors_copy_prox_event().
 */
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <ptrauth.h>
#include <string.h>

#include "NuwaSensorsHid.h"
#include "NuwaSensorEventAbi.h"
#include "NuwaSensorHid.h"

extern "C" {
volatile uint32_t native_sensor_hid[5][5];

/* Wired from NuwaSensorProbe.cpp. */
void nuwa_sensors_set_prox_mode(uint64_t mode);
int nuwa_sensors_copy_prox_event(uint32_t type, uint16_t *mask_out, uint32_t *level_out);

#if NUWA_HID_EVENT_ABI
OSObject *nuwa_event_ambient_light(uint64_t ts, uint32_t level, uint32_t ch0, uint32_t ch1,
                                   uint32_t ch2, uint32_t ch3, uint32_t options);
OSObject *nuwa_event_proximity(uint64_t ts, uint16_t mask, uint32_t level, uint32_t options);
IOReturn nuwa_hid_driver_set_properties(IOService *driver, OSObject *properties);
void nuwa_hid_driver_dispatch_event(IOService *driver, OSObject *event, uint32_t options);
OSObject *nuwa_hid_driver_copy_event(IOService *driver, uint32_t type, OSObject *matching, uint32_t options);
#endif
}

namespace {
IOWorkLoop *gLoop = nullptr;
void *gProvider = nullptr;
volatile uint32_t gUnboundMask = 0u;
volatile int gOrientPending = 0;
volatile uint32_t gProxHookActive = 0u;

#if NUWA_HID_EVENT_ABI
IOService *gDriver[NSH_KIND_COUNT];
alignas(16) uintptr_t gDriverTable[2 + kNuwaDriverSlotCount];
volatile uint32_t gDriverTableReady = 0u;
uintptr_t gOriginalDriverVtable = 0u;
volatile int32_t gLux = -1;

constexpr uint64_t kCxxVtableDiversity = 0xcda1u;

inline uintptr_t stripIa(uintptr_t v) {
    return reinterpret_cast<uintptr_t>(ptrauth_strip(reinterpret_cast<void *>(v), ptrauth_key_asia));
}
inline uintptr_t stripDa(uintptr_t v) {
    return reinterpret_cast<uintptr_t>(ptrauth_strip(reinterpret_cast<void *>(v), ptrauth_key_asda));
}
inline uintptr_t signIa(uintptr_t v, uint64_t mod) {
    return reinterpret_cast<uintptr_t>(ptrauth_sign_unauthenticated(reinterpret_cast<void *>(v), ptrauth_key_asia, mod));
}
inline uintptr_t signDa(uintptr_t v, uint64_t mod) {
    return reinterpret_cast<uintptr_t>(ptrauth_sign_unauthenticated(reinterpret_cast<void *>(v), ptrauth_key_asda, mod));
}
inline uint64_t blendModifier(uintptr_t storage, uint32_t diversity) {
    return (static_cast<uint64_t>(diversity) << 48) |
           (static_cast<uint64_t>(storage) & 0x0000ffffffffffffull);
}

unsigned kindOf(IOService *driver) {
    for (unsigned k = 0; k < NSH_KIND_COUNT; ++k) {
        if (__atomic_load_n(&gDriver[k], __ATOMIC_ACQUIRE) == driver) return k;
    }
    return NSH_KIND_COUNT;
}

IOReturn hookSetProperties(IOService *driver, OSObject *properties) {
    OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
    const unsigned kind = kindOf(driver);
    if (dict && kind == NSH_KIND_PROX) {
        if (OSNumber *n = OSDynamicCast(OSNumber, dict->getObject("DetectionMode"))) {
            nuwa_sensors_set_prox_mode(n->unsigned64BitValue());
        }
    }
    return nuwa_hid_driver_set_properties(driver, properties);
}

OSObject *hookCopyEvent(IOService *driver, uint32_t type, OSObject *matching, uint32_t options) {
    const unsigned kind = kindOf(driver);
    if (kind == NSH_KIND_LIGHT && type == NSH_EVENT_AMBIENT_LIGHT) {
        const int32_t lux = __atomic_load_n(&gLux, __ATOMIC_ACQUIRE);
        if (lux >= 0) {
            return nuwa_event_ambient_light(mach_absolute_time(), static_cast<uint32_t>(lux), 0, 0, 0, 0, 0);
        }
    } else if (kind == NSH_KIND_PROX && type == NSH_EVENT_PROXIMITY) {
        uint16_t mask = 0u;
        uint32_t level = 0u;
        if (nuwa_sensors_copy_prox_event(type, &mask, &level)) {
            return nuwa_event_proximity(mach_absolute_time(), mask, level, 0);
        }
    }
    return nuwa_hid_driver_copy_event(driver, type, matching, options);
}

IOReturn dispatchEventAction(OSObject *, void *driver, void *event, void *, void *) {
    if (driver && event) {
        nuwa_hid_driver_dispatch_event(static_cast<IOService *>(driver), static_cast<OSObject *>(event), 0);
    }
    return kIOReturnSuccess;
}

bool buildDriverTable(const uintptr_t *original) {
    if (__atomic_load_n(&gDriverTableReady, __ATOMIC_ACQUIRE)) return true;
    if (!original) return false;
    gOriginalDriverVtable = reinterpret_cast<uintptr_t>(original);
    gDriverTable[0] = original[-2];
    gDriverTable[1] = original[-1];
    const uintptr_t setProps = stripIa(reinterpret_cast<uintptr_t>(&hookSetProperties));
    const uintptr_t copyEv = stripIa(reinterpret_cast<uintptr_t>(&hookCopyEvent));
    for (unsigned i = 0; i < kNuwaDriverSlotCount; ++i) {
        uintptr_t target = stripIa(original[i]);
        if (i == kNuwaDriverSetPropertiesSlot) target = setProps;
        else if (i == kNuwaDriverCopyEventSlot) target = copyEv;
        const uintptr_t slot = reinterpret_cast<uintptr_t>(&gDriverTable[2 + i]);
        gDriverTable[2 + i] = signIa(target, blendModifier(slot, kNuwaDriverSlotDiversities[i]));
    }
    __atomic_store_n(&gDriverTableReady, 1u, __ATOMIC_RELEASE);
    return true;
}

bool qualifyDriver(IOService *driver, const uintptr_t **out_table, uint32_t *out_reason) {
    if (!driver || !out_table) { if (out_reason) *out_reason = 0xE2FCu; return false; }
    const OSMetaClass *meta = driver->getMetaClass();
    const char *name = meta ? meta->getClassName() : nullptr;
    if (!driver->metaCast("IOHIDEventDriver")) {
        if (out_reason) *out_reason = 0xE2FEu;
        return false;
    }
    static uint32_t sLoggedClass = 0u;
    if (!__atomic_exchange_n(&sLoggedClass, 1u, __ATOMIC_RELAXED)) {
        IOLog("[nuwa-sensor-hid] qualifyDriver matched class=%s\n", name ? name : "?");
    }
    const uintptr_t vptr = __atomic_load_n(reinterpret_cast<uintptr_t *>(driver), __ATOMIC_ACQUIRE);
    const uintptr_t live_vtable = stripDa(vptr);
    if (!live_vtable) { if (out_reason) *out_reason = 0xE2FDu; return false; }
    const uintptr_t *table = reinterpret_cast<const uintptr_t *>(live_vtable);
    /* Verify all 220 slots against 22G100 PAC diversities (matches NativeHidInput.cpp). */
    for (unsigned i = 0; i < kNuwaDriverSlotCount; ++i) {
        const uintptr_t entry = table[i];
        const uintptr_t target = stripIa(entry);
        if (!entry || !target) { if (out_reason) *out_reason = 0xE200u | (i & 0xFFu); return false; }
        const uint64_t mod = blendModifier(reinterpret_cast<uintptr_t>(&table[i]), kNuwaDriverSlotDiversities[i]);
        if (signIa(target, mod) != entry) { if (out_reason) *out_reason = 0xE200u | (i & 0xFFu); return false; }
    }
    *out_table = table;
    return true;
}

void storeVptr(IOService *driver, uintptr_t table) {
    const uint64_t mod = blendModifier(reinterpret_cast<uintptr_t>(driver), static_cast<uint32_t>(kCxxVtableDiversity));
    __atomic_store_n(reinterpret_cast<uintptr_t *>(driver), signDa(table, mod), __ATOMIC_RELEASE);
}

void feedEvent(unsigned kind, uint32_t value, uint32_t level) {
    IOService *driver = __atomic_load_n(&gDriver[kind], __ATOMIC_ACQUIRE);
    if (!driver || !gLoop) {
        native_sensor_hid[kind][3] = native_sensor_hid[kind][3] + 1u;
        return;
    }
    OSObject *event = nullptr;
    if (kind == NSH_KIND_LIGHT) {
        event = nuwa_event_ambient_light(mach_absolute_time(), value, 0, 0, 0, 0, 0);
    } else if (kind == NSH_KIND_PROX) {
        event = nuwa_event_proximity(mach_absolute_time(), static_cast<uint16_t>(value), level, 0);
    }
    if (!event) {
        native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
        return;
    }
    driver->retain();
    const IOReturn rc = gLoop->runAction(dispatchEventAction, nullptr, driver, event, nullptr, nullptr);
    event->release();
    driver->release();
    if (rc == kIOReturnSuccess) native_sensor_hid[kind][1] = native_sensor_hid[kind][1] + 1u;
    else native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
    native_sensor_hid[kind][4] = static_cast<uint32_t>(rc);
}
#endif
} // namespace

class NuwaSensorHid : public IOHIDDevice {
    OSDeclareDefaultStructors(NuwaSensorHid)
    unsigned kind = NSH_KIND_COUNT;
    bool sensorOnly = false;
    bool eventDriverFound = false;
    int lastOrient = -1;
    IOBufferMemoryDescriptor *reportBuf = nullptr;
    static constexpr uint32_t kReportCap = 128;

public:
    static NuwaSensorHid *gDevice[NSH_KIND_COUNT];

    void setKind(unsigned k) { kind = k; }
    void setSensorOnly(bool so) { sensorOnly = so; }

    IOWorkLoop *getWorkLoop() const override { return gLoop; }

    bool handleStart(IOService *) override {
        const NuwaHidKind *info = nsh_kind(kind);
        if (!info || !gLoop) return false;
        setProperty("HIDDefaultBehavior", kOSBooleanTrue);
        setProperty("Built-In", kOSBooleanTrue);
        setProperty("NeedsHostState", kOSBooleanFalse);
        setProperty("Transport", info->transport);
        setProperty("Product", info->product);
        if (info->placement) {
            setProperty("Placement", static_cast<unsigned long long>(info->placement), 32);
        }
        reportBuf = IOBufferMemoryDescriptor::withCapacity(kReportCap, kIODirectionNone);
        if (!reportBuf) return false;
        native_sensor_hid[kind][0] = 1u;
        return true;
    }

    void free() override {
        OSSafeReleaseNULL(reportBuf);
        IOHIDDevice::free();
    }

    IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override {
        if (!descriptor) return kIOReturnBadArgument;
        uint8_t buf[256];
        uint32_t len = 0u;
        if (nsh_combined_descriptor(kind, sensorOnly ? 1 : 0, buf, sizeof(buf), &len) != 0) {
            return kIOReturnUnsupported;
        }
        IOBufferMemoryDescriptor *desc = IOBufferMemoryDescriptor::withBytes(buf, len, kIODirectionNone);
        if (!desc) return kIOReturnNoMemory;
        *descriptor = desc;
        return kIOReturnSuccess;
    }

    OSString *newTransportString() const override {
        const NuwaHidKind *info = nsh_kind(kind);
        return OSString::withCString(info ? info->transport : "ADSP");
    }

    OSString *newProductString() const override {
        const NuwaHidKind *info = nsh_kind(kind);
        return OSString::withCString(info ? info->product : "Nuwa Sensor");
    }

    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType reportType, IOOptionBits) override {
        if (kind == NSH_KIND_PROX && reportType == kIOHIDReportTypeFeature && report && report->getLength() >= 2u) {
            uint8_t b[8] = {};
            const IOByteCount n = (report->getLength() < sizeof(b)) ? report->getLength() : sizeof(b);
            report->readBytes(0, b, n);
            if (b[0] == 1u || b[0] == 2u) {
                uint32_t mode = 0u;
                memcpy(&mode, b + 1, (n >= 5u) ? 4u : (n - 1u));
                nuwa_sensors_set_prox_mode(mode);
            }
        }
        return kIOReturnSuccess;
    }

    void stampEntry(IORegistryEntry *entry) {
        const NuwaHidKind *info = nsh_kind(kind);
        if (!entry || !info) return;
        entry->setProperty("Built-In", kOSBooleanTrue);
        entry->setProperty("NeedsHostState", kOSBooleanFalse);
        entry->setProperty("PrimaryUsagePage", static_cast<unsigned long long>(info->page), 32);
        entry->setProperty("PrimaryUsage", static_cast<unsigned long long>(info->usage), 32);
        entry->setProperty("Transport", info->transport);
        if (info->placement) {
            entry->setProperty("Placement", static_cast<unsigned long long>(info->placement), 32);
        }
        uint16_t pairs[2][2] = {};
        const unsigned count = nsh_stamp_pairs(kind, pairs);
        if (count) {
            OSArray *arr = OSArray::withCapacity(count);
            for (unsigned i = 0; i < count && arr; ++i) {
                OSDictionary *d = OSDictionary::withCapacity(2);
                OSNumber *pg = OSNumber::withNumber(pairs[i][0], 32);
                OSNumber *us = OSNumber::withNumber(pairs[i][1], 32);
                if (d && pg && us) {
                    d->setObject("DeviceUsagePage", pg);
                    d->setObject("DeviceUsage", us);
                    arr->setObject(d);
                }
                OSSafeReleaseNULL(pg);
                OSSafeReleaseNULL(us);
                OSSafeReleaseNULL(d);
            }
            if (arr) {
                entry->setProperty("DeviceUsagePairs", arr);
                arr->release();
            }
        }
    }

    static IORegistryEntry *findDriver(IORegistryEntry *parent, unsigned depth) {
        if (!parent || !depth) return nullptr;
        OSIterator *it = parent->getChildIterator(gIOServicePlane);
        if (!it) return nullptr;
        IORegistryEntry *found = nullptr;
        while (OSObject *child = it->getNextObject()) {
            IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, child);
            if (!entry) continue;
            if (entry->metaCast("IOHIDEventDriver")) {
                found = entry;
                break;
            }
            if ((found = findDriver(entry, depth - 1))) break;
        }
        it->release();
        return found;
    }

    void bindDriverIfReady() {
        if (eventDriverFound) return;
        unsigned children = 0u;
        if (OSIterator *it = getChildIterator(gIOServicePlane)) {
            while (it->getNextObject()) ++children;
            it->release();
        }
        native_sensor_hid[kind][3] = children;
        IORegistryEntry *drvEntry = findDriver(this, 4);
        if (!drvEntry) {
            native_sensor_hid[kind][4] = 0x1000u | (children & 0xffu);
            return;
        }
        stampEntry(this);
        if (IORegistryEntry *iface = drvEntry->getParentEntry(gIOServicePlane)) {
            stampEntry(iface);
        }
        stampEntry(drvEntry);
        eventDriverFound = true;
        __atomic_fetch_and(&gUnboundMask, ~(1u << kind), __ATOMIC_ACQ_REL);
        native_sensor_hid[kind][0] = 3u;
        native_sensor_hid[kind][4] = 0u;

#if NUWA_HID_EVENT_ABI
        if (kind == NSH_KIND_LIGHT || kind == NSH_KIND_PROX) {
            IOService *drvSvc = OSDynamicCast(IOService, drvEntry);
            const uintptr_t *orig = nullptr;
            uint32_t qreason = 0xE2u;
            if (!drvSvc) {
                native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
                native_sensor_hid[kind][4] = 0xE1u;
            } else if (!qualifyDriver(drvSvc, &orig, &qreason)) {
                native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
                native_sensor_hid[kind][4] = qreason;
            } else if (!buildDriverTable(orig)) {
                native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
                native_sensor_hid[kind][4] = 0xE3u;
            } else {
                drvSvc->retain();
                __atomic_store_n(&gDriver[kind], drvSvc, __ATOMIC_RELEASE);
                storeVptr(drvSvc, reinterpret_cast<uintptr_t>(&gDriverTable[2]));
                native_sensor_hid[kind][0] = 4u;
                if (kind == NSH_KIND_PROX) __atomic_store_n(&gProxHookActive, 1u, __ATOMIC_RELEASE);
            }
        }
#endif
    }

    void submitBytes(const uint8_t *bytes, uint32_t len) {
        if (!eventDriverFound || !reportBuf || !bytes || !len || len > kReportCap) {
            native_sensor_hid[kind][3] = native_sensor_hid[kind][3] + 1u;
            return;
        }
        memcpy(reportBuf->getBytesNoCopy(), bytes, len);
        reportBuf->setLength(len);
        const IOReturn rc = handleReport(reportBuf, kIOHIDReportTypeInput);
        if (rc == kIOReturnSuccess) native_sensor_hid[kind][1] = native_sensor_hid[kind][1] + 1u;
        else native_sensor_hid[kind][2] = native_sensor_hid[kind][2] + 1u;
        native_sensor_hid[kind][4] = static_cast<uint32_t>(rc);
    }

    static IOReturn sampleAction(OSObject *owner, void *a0, void *a1, void *a2, void *) {
        NuwaSensorHid *self = static_cast<NuwaSensorHid *>(owner);
        if (!self) return kIOReturnBadArgument;
        self->bindDriverIfReady();
        uint8_t rpt[7] = {};
        if (nsh_pack_motion_report(self->kind,
                                   static_cast<int32_t>(reinterpret_cast<intptr_t>(a0)),
                                   static_cast<int32_t>(reinterpret_cast<intptr_t>(a1)),
                                   static_cast<int32_t>(reinterpret_cast<intptr_t>(a2)),
                                   rpt) == 7) {
            self->submitBytes(rpt, 7u);
        }
        return kIOReturnSuccess;
    }

    static IOReturn orientAction(OSObject *owner, void *a0, void *, void *, void *) {
        NuwaSensorHid *self = static_cast<NuwaSensorHid *>(owner);
        if (!self) return kIOReturnBadArgument;
        self->bindDriverIfReady();
        const int state = static_cast<int>(reinterpret_cast<intptr_t>(a0));
        self->lastOrient = state;
        if (!self->eventDriverFound) return kIOReturnNotReady;
        uint64_t ns = 0u;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        uint8_t rpt[10] = {};
        if (nsh_orient_report(state, ns / 1000ULL, rpt) == 10) {
            self->submitBytes(rpt, 10u);
            __atomic_store_n(&gOrientPending, 0, __ATOMIC_RELEASE);
        }
        return kIOReturnSuccess;
    }

    static IOReturn pollAction(OSObject *, void *, void *, void *, void *) {
        for (unsigned k = 0; k < NSH_KIND_COUNT; ++k) {
            if (NuwaSensorHid *dev = gDevice[k]) dev->bindDriverIfReady();
        }
        if (__atomic_load_n(&gOrientPending, __ATOMIC_ACQUIRE) && gDevice[NSH_KIND_ORIENT] &&
            gDevice[NSH_KIND_ORIENT]->lastOrient >= 1) {
            orientAction(gDevice[NSH_KIND_ORIENT],
                         reinterpret_cast<void *>(static_cast<intptr_t>(gDevice[NSH_KIND_ORIENT]->lastOrient)),
                         nullptr, nullptr, nullptr);
        }
        return kIOReturnSuccess;
    }
};

OSDefineMetaClassAndStructors(NuwaSensorHid, IOHIDDevice)
NuwaSensorHid *NuwaSensorHid::gDevice[NSH_KIND_COUNT];

extern "C" void nuwa_sensor_hid_set_provider(void *resource) {
    __atomic_store_n(&gProvider, resource, __ATOMIC_RELEASE);
}

extern "C" int nuwa_sensor_hid_publish(void *provider, unsigned kind, unsigned flags) {
    if (kind >= NSH_KIND_COUNT || !provider) return -1;
    if (!gLoop) gLoop = IOWorkLoop::workLoop();
    if (!gLoop) return -2;
    if (NuwaSensorHid::gDevice[kind]) return 0;
    NuwaSensorHid *dev = new NuwaSensorHid;
    if (!dev) return -3;
    dev->setKind(kind);
    dev->setSensorOnly((flags & 1u) != 0u);
    IOService *res = static_cast<IOService *>(provider);
    const bool attached = dev->init() && dev->attach(res);
    const bool started = attached && dev->start(res);
    if (!started) {
        if (attached) dev->detach(res);
        OSSafeReleaseNULL(dev);
        native_sensor_hid[kind][0] = 2u;
        return -4;
    }
    NuwaSensorHid::gDevice[kind] = dev;
    __atomic_fetch_or(&gUnboundMask, 1u << kind, __ATOMIC_ACQ_REL);
    return 0;
}

extern "C" void nuwa_sensor_hid_dispatch_sample(unsigned kind, int32_t x, int32_t y, int32_t z) {
    if (kind >= 2u || !gLoop || !NuwaSensorHid::gDevice[kind]) return;
    gLoop->runAction(NuwaSensorHid::sampleAction, NuwaSensorHid::gDevice[kind],
                     reinterpret_cast<void *>(static_cast<intptr_t>(x)),
                     reinterpret_cast<void *>(static_cast<intptr_t>(y)),
                     reinterpret_cast<void *>(static_cast<intptr_t>(z)),
                     nullptr);
}

extern "C" void nuwa_sensor_hid_dispatch_orientation(int state) {
    if (!gLoop || !NuwaSensorHid::gDevice[NSH_KIND_ORIENT]) return;
    __atomic_store_n(&gOrientPending, 1, __ATOMIC_RELEASE);
    gLoop->runAction(NuwaSensorHid::orientAction, NuwaSensorHid::gDevice[NSH_KIND_ORIENT],
                     reinterpret_cast<void *>(static_cast<intptr_t>(state)),
                     nullptr, nullptr, nullptr);
}

extern "C" void nuwa_sensor_hid_dispatch_light(int32_t lux) {
#if NUWA_HID_EVENT_ABI
    const uint32_t value = nsh_light_lux(lux);
    __atomic_store_n(&gLux, static_cast<int32_t>(value), __ATOMIC_RELEASE);
    feedEvent(NSH_KIND_LIGHT, value, 0u);
#else
    (void)lux;
#endif
}

extern "C" void nuwa_sensor_hid_dispatch_proximity(int near, int32_t raw_adc) {
#if NUWA_HID_EVENT_ABI
    const uint32_t mask = nsh_prox_mask(near);
    const uint32_t level = nsh_prox_level(raw_adc);
    feedEvent(NSH_KIND_PROX, mask, level);
#else
    (void)near;
    (void)raw_adc;
#endif
}

extern "C" void nuwa_sensor_hid_poll(void) {
    void *prov = __atomic_load_n(&gProvider, __ATOMIC_ACQUIRE);
    if (prov && !NuwaSensorHid::gDevice[0]) {
        for (unsigned k = 0; k < NSH_KIND_COUNT; ++k) {
            (void)nuwa_sensor_hid_publish(prov, k, 0u);
        }
    }
    if (!gLoop) return;
    if (!__atomic_load_n(&gUnboundMask, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&gOrientPending, __ATOMIC_ACQUIRE)) {
        return;
    }
    for (unsigned k = 0; k < NSH_KIND_COUNT; ++k) {
        if (NuwaSensorHid::gDevice[k]) {
            gLoop->runAction(NuwaSensorHid::pollAction, NuwaSensorHid::gDevice[k], nullptr, nullptr, nullptr, nullptr);
            break;
        }
    }
}

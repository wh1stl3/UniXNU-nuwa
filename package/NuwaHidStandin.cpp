// SPDX-License-Identifier: BSD-2-Clause-Patent
// Software enumeration by default; optional keyboard-first / 1-finger report path via opt-in boot args.
#include "OriginalHidDeviceABI.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOWorkLoop.h>
#include <kern/clock.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
kern_return_t OSKextLoadKextWithIdentifier(const char *);
void nuwa_hid_static_init() __asm__("__GLOBAL__sub_I_NuwaHidStandin.cpp");
volatile uint32_t native_touch_seq, native_touch_count, native_touch_hid_reports;
volatile uint64_t nuwa_last_touch_ns = 0;
volatile uint32_t nuwa_hid_rpt_ok, nuwa_hid_rpt_err, nuwa_hid_rpt_offline;
volatile int32_t nuwa_hid_rpt_last_err;
uint32_t nuwa_hid_stage, nuwa_hid_kbd_first, nuwa_hid_rpt_optin;
int32_t nuwa_hid_hss = -1;
char nuwa_hid_child_cls[24] = "-";
char nuwa_hid_uc_cls[24] = "-";
volatile int native_touch_xs[12], native_touch_ys[12], native_touch_ids[12];
void native_touch_set_sink(void (*)(void *), void *) {}
void native_buttons_set_sink(void (*)(void *, uint32_t), void *) {}
bool native_hid_input_requested() { return false; }
void native_hid_input_observed(unsigned stage, int result) {
    IOLog("NuwaHidStandin: stage=%u result=%#x\n", stage, result);
}
}

class NuwaHidStandin;

namespace {
bool g_nuwa_hid_kbd_first = false;
bool g_nuwa_hid_rpt_optin = false;
NuwaHidStandin *g_nuwa_hid_device = nullptr;
IOLock *g_nuwa_hid_lock = nullptr;

void nuwa_hid_read_boot_opts() {
    unsigned kf = 0, rpt = 0;
    g_nuwa_hid_kbd_first = PE_parse_boot_argn("nuwa-hid-kf", &kf, sizeof(kf)) && kf == 1;
    g_nuwa_hid_rpt_optin = PE_parse_boot_argn("nuwa-hid-rpt", &rpt, sizeof(rpt)) && rpt == 1;
    __atomic_store_n(&nuwa_hid_kbd_first, g_nuwa_hid_kbd_first ? 1u : 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&nuwa_hid_rpt_optin, g_nuwa_hid_rpt_optin ? 1u : 0u, __ATOMIC_RELAXED);
}

void copy_diag_str(char dst[24], const char *src) {
    if (!src || !src[0]) {
        dst[0] = '-';
        dst[1] = '\0';
        return;
    }
    unsigned i = 0;
    for (; i < 23 && src[i]; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}
}

// Touch screen first (default); retain the original generic keyboard personality.
// Fields adapted from UniXNU/ShengHidInput@71a40e76 (same license).
static const uint8_t descriptor[] = {
    // Touch Screen application, one logical Finger and the Contact Count.
    0x05,0x0d,0x09,0x04,0xa1,0x01,0x85,0x03,
    0x09,0x22,0xa1,0x02,0x09,0x42,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x01,0x81,0x02,0x09,0x47,0x81,0x02,
    0x75,0x06,0x95,0x01,0x81,0x03,
    0x09,0x51,0x75,0x08,0x95,0x01,0x15,0x00,0x26,0xff,0x00,0x81,0x02,
    0x05,0x01,0x09,0x30,0x15,0x00,0x26,0xff,0x7f,0x75,0x10,0x95,0x01,
    0x81,0x02,0x09,0x31,0x81,0x02,0x05,0x0d,0xc0,
    0x09,0x54,0x75,0x08,0x95,0x01,0x15,0x00,0x25,0x01,0x81,0x02,0xc0,
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x08,0x81,0x02,0x75,0x08,0x95,0x01,0x81,0x03,
    0x19,0x00,0x29,0x65,0x15,0x00,0x25,0x65,
    0x75,0x08,0x95,0x06,0x81,0x00,0xc0
};

// Keyboard-first composite variant (opt-in via nuwa-hid-kf=1): Generic Keyboard ID 1,
// Consumer Control ID 2 (Home/Power/Vol+/Vol-), and 1-finger Touch Screen ID 3 (8-byte report).
static const uint8_t descriptor_kbd_first[] = {
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x08,0x81,0x02,0x75,0x08,0x95,0x01,0x81,0x03,
    0x19,0x00,0x29,0x65,0x15,0x00,0x25,0x65,
    0x75,0x08,0x95,0x06,0x81,0x00,0xc0,
    0x05,0x0c,0x09,0x01,0xa1,0x01,0x85,0x02,
    0x05,0x0c,0x09,0x40,0x09,0x30,0x09,0xe9,0x09,0xea,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x04,0x81,0x02,0x75,0x04,0x95,0x01,0x81,0x03,0xc0,
    0x05,0x0d,0x09,0x04,0xa1,0x01,0x85,0x03,
    0x09,0x22,0xa1,0x02,0x09,0x42,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x01,0x81,0x02,0x09,0x47,0x81,0x02,
    0x75,0x06,0x95,0x01,0x81,0x03,
    0x09,0x51,0x75,0x08,0x95,0x01,0x15,0x00,0x26,0xff,0x00,0x81,0x02,
    0x05,0x01,0x09,0x30,0x15,0x00,0x26,0xff,0x7f,0x75,0x10,0x95,0x01,
    0x81,0x02,0x09,0x31,0x81,0x02,0x05,0x0d,0xc0,
    0x09,0x54,0x75,0x08,0x95,0x01,0x15,0x00,0x25,0x01,0x81,0x02,0xc0
};

class NuwaHidStandin : public IOHIDDevice {
    OSDeclareDefaultStructors(NuwaHidStandin)
    IOWorkLoop *loop = nullptr;
public:
    bool init(OSDictionary *properties = nullptr) override {
        if (!IOHIDDevice::init(properties)) return false;
        nuwa_hid_read_boot_opts();
        loop = IOWorkLoop::workLoop();
        if (!loop || !setProperty("HIDDefaultBehavior", true) ||
            !setProperty("Built-In", true) ||
            !setProperty("DisplayIntegrated", true)) {
            return false;
        }
        if (g_nuwa_hid_kbd_first) {
            return true;
        }
        return setProperty("PrimaryUsagePage", 0x0dULL, 32) &&
            setProperty("PrimaryUsage", 4ULL, 32);
    }
    void free() override {
        OSSafeReleaseNULL(loop);
        IOHIDDevice::free();
    }
    IOWorkLoop *getWorkLoop() const override { return loop; }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        const uint8_t *bytes = g_nuwa_hid_kbd_first ? descriptor_kbd_first : descriptor;
        size_t len = g_nuwa_hid_kbd_first ? sizeof(descriptor_kbd_first) : sizeof(descriptor);
        *out = IOBufferMemoryDescriptor::withBytes(bytes, len, kIODirectionNone);
        return *out ? kIOReturnSuccess : kIOReturnNoMemory;
    }
};
OSDefineMetaClassAndStructors(NuwaHidStandin, IOHIDDevice)

namespace {
bool classReady(const char *name, unsigned size = 0) {
    const OSSymbol *symbol = OSSymbol::withCString(name);
    if (!symbol) return false;
    const OSMetaClass *meta = OSMetaClass::getMetaClassWithName(symbol);
    symbol->release();
    return meta && (!size || meta->getClassSize() == size);
}

IOService *registeredChild(IOService *parent, const char *name) {
    OSIterator *it = parent->getChildIterator(gIOServicePlane);
    if (!it) return nullptr;
    IOService *found = nullptr;
    while (OSObject *child = it->getNextObject()) {
        IOService *service = OSDynamicCast(IOService, child);
        if (service && service->metaCast(name) && !service->isInactive() &&
            (service->getState() & kIOServiceRegisteredState)) {
            service->retain();
            found = service;
            break;
        }
    }
    it->release();
    return found;
}

bool publishDigitizer(IOService *service) {
    return service->setProperty("Built-In", true) &&
        service->setProperty("DisplayIntegrated", true) &&
        service->setProperty("PrimaryUsagePage", 0x0dULL, 32) &&
        service->setProperty("PrimaryUsage", 4ULL, 32);
}

void logServiceChildren(IOService *parent, const char *label) {
    OSIterator *it = parent->getChildIterator(gIOServicePlane);
    if (!it) return;
    while (OSObject *child = it->getNextObject()) {
        IOService *svc = OSDynamicCast(IOService, child);
        if (!svc) continue;
        const char *cls = svc->getMetaClass() ? svc->getMetaClass()->getClassName() : "?";
        OSString *uc = OSDynamicCast(OSString, svc->getProperty("IOUserClientClass"));
        OSBoolean *hss = OSDynamicCast(OSBoolean, svc->getProperty("HIDServiceSupport"));
        IOLog("NuwaHidStandin: %s child=%s state=%#x uc=%s hss=%d\n",
              label, cls ? cls : "?", static_cast<unsigned>(svc->getState()),
              uc ? uc->getCStringNoCopy() : "-", hss ? (hss->getValue() ? 1 : 0) : -1);
    }
    it->release();
}
}

extern "C" IOReturn nuwa_hid_send_1finger(bool tip, uint16_t x, uint16_t y,
                                          uint8_t contact_id, uint8_t count) {
    IOHIDDevice *dev = __atomic_load_n(&g_nuwa_hid_device, __ATOMIC_ACQUIRE);
    if (!dev) {
        __atomic_fetch_add(&nuwa_hid_rpt_err, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&nuwa_hid_rpt_last_err, kIOReturnNotReady, __ATOMIC_RELAXED);
        return kIOReturnNotReady;
    }
    uint16_t cx = x > 0x7fffu ? 0x7fffu : x;
    uint16_t cy = y > 0x7fffu ? 0x7fffu : y;
    uint8_t pkt[8] = {
        3,
        static_cast<uint8_t>(tip ? 0x03u : 0x02u),
        contact_id,
        static_cast<uint8_t>(cx & 0xffu),
        static_cast<uint8_t>((cx >> 8) & 0x7fu),
        static_cast<uint8_t>(cy & 0xffu),
        static_cast<uint8_t>((cy >> 8) & 0x7fu),
        static_cast<uint8_t>(count ? 1u : 0u),
    };
    IOMemoryDescriptor *desc = IOBufferMemoryDescriptor::withBytes(pkt, sizeof(pkt), kIODirectionNone);
    if (!desc) {
        __atomic_fetch_add(&nuwa_hid_rpt_err, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&nuwa_hid_rpt_last_err, kIOReturnNoMemory, __ATOMIC_RELAXED);
        return kIOReturnNoMemory;
    }
    if (g_nuwa_hid_lock) IOLockLock(g_nuwa_hid_lock);
    IOReturn rc = dev->handleReport(desc, kIOHIDReportTypeInput, 0);
    if (g_nuwa_hid_lock) IOLockUnlock(g_nuwa_hid_lock);
    desc->release();
    __atomic_store_n(&nuwa_hid_rpt_last_err, static_cast<int32_t>(rc), __ATOMIC_RELAXED);
    if (rc == kIOReturnSuccess) {
        __atomic_fetch_add(&nuwa_hid_rpt_ok, 1u, __ATOMIC_RELAXED);
        __atomic_fetch_add(&native_touch_hid_reports, 1u, __ATOMIC_RELAXED);
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        __atomic_store_n(&nuwa_last_touch_ns, ns, __ATOMIC_RELAXED);
    } else {
        if (rc == kIOReturnOffline) {
            __atomic_fetch_add(&nuwa_hid_rpt_offline, 1u, __ATOMIC_RELAXED);
        }
        __atomic_fetch_add(&nuwa_hid_rpt_err, 1u, __ATOMIC_RELAXED);
    }
    return rc;
}

extern "C" IOReturn nuwa_hid_send_buttons(uint8_t mask) {
    IOHIDDevice *dev = __atomic_load_n(&g_nuwa_hid_device, __ATOMIC_ACQUIRE);
    if (!dev) {
        return kIOReturnNotReady;
    }
    uint8_t pkt[2] = {2, static_cast<uint8_t>(mask & 0x0fu)};
    IOMemoryDescriptor *desc = IOBufferMemoryDescriptor::withBytes(pkt, sizeof(pkt), kIODirectionNone);
    if (!desc) {
        return kIOReturnNoMemory;
    }
    if (g_nuwa_hid_lock) IOLockLock(g_nuwa_hid_lock);
    IOReturn rc = dev->handleReport(desc, kIOHIDReportTypeInput, 0);
    if (g_nuwa_hid_lock) IOLockUnlock(g_nuwa_hid_lock);
    desc->release();
    if (rc == kIOReturnSuccess) {
        __atomic_fetch_add(&nuwa_hid_rpt_ok, 1u, __ATOMIC_RELAXED);
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
        __atomic_store_n(&nuwa_last_touch_ns, ns, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&nuwa_hid_rpt_err, 1u, __ATOMIC_RELAXED);
    }
    return rc;
}

// 20H392 (IOHIDFamily-1915.140.3.702.1, arm64) edge-contact wrapper for IOHIDEventDriver:
// sets kIOHIDDigitizerEventFromEdgeTip (0x800) on contacts starting near a panel edge so
// SpringBoard home-bar swipe-up unlock and edge gestures recognize them.
namespace edge {
enum { kSlots = 219, kDispatch = 198, kGetType = 18, kGetInteger = 23, kSetInteger = 24, kGetFixed = 25, kContacts = 256 };
enum : uint32_t { kDigitizer = 11, kX = 0xB0000, kY = 0xB0001, kIndex = 0xB0005, kMask = 0xB0007, kTouch = 0xB0009, kMaskTouch = 2, kFromEdgeTip = 0x800 };
static constexpr int32_t kEdgeX = 24 * 65536 / 1440;
static constexpr int32_t kEdgeY = 80 * 65536 / 3200;
static constexpr int32_t kEdgeKbdY = 2100 * 65536 / 3200;  // exempt keyboard area from left/right edge-tip hijacking
static uintptr_t wrappedVtable[kSlots];
static uintptr_t originalDispatch;
static bool fromEdge[kContacts];

template <typename R, typename... A>
static R call(void *object, unsigned slot, A... args) {
    return reinterpret_cast<R (*)(void *, A...)>((*reinterpret_cast<uintptr_t **>(object))[slot])(object, args...);
}

static bool mark(void *child) {
    if (call<uint32_t, IOOptionBits>(child, kGetType, 0) != kDigitizer) return false;
    const uint32_t index = static_cast<uint32_t>(call<int32_t, uint32_t, IOOptionBits>(child, kGetInteger, kIndex, 0));
    if (index >= kContacts) return false;
    const uint32_t mask = static_cast<uint32_t>(call<int32_t, uint32_t, IOOptionBits>(child, kGetInteger, kMask, 0));
    const bool touch = call<int32_t, uint32_t, IOOptionBits>(child, kGetInteger, kTouch, 0) != 0;
    if ((mask & kMaskTouch) && touch) {
        const int32_t x = call<int32_t, uint32_t, IOOptionBits>(child, kGetFixed, kX, 0);
        const int32_t y = call<int32_t, uint32_t, IOOptionBits>(child, kGetFixed, kY, 0);
        const bool lrEdge = (y < kEdgeKbdY) && (x < kEdgeX || x > 65536 - kEdgeX);
        const bool tbEdge = (y < kEdgeY || y > 65536 - kEdgeY);
        fromEdge[index] = lrEdge || tbEdge;
    }
    const bool edged = fromEdge[index];
    if (edged) call<void, uint32_t, int32_t, IOOptionBits>(child, kSetInteger, kMask, static_cast<int32_t>(mask | kFromEdgeTip), 0);
    if (!touch && (mask & kMaskTouch)) fromEdge[index] = false;
    return edged;
}

static void dispatch(IOService *self, OSObject *event, IOOptionBits options) {
    if (event && call<uint32_t, IOOptionBits>(event, kGetType, 0) == kDigitizer) {
        OSArray *children = *reinterpret_cast<OSArray **>(reinterpret_cast<uint8_t *>(event) + 24);
        if (children && OSDynamicCast(OSArray, children) && children->getCount()) {
            bool any = false;
            for (unsigned i = 0; i < children->getCount(); ++i) {
                OSObject *child = children->getObject(i);
                if (child && child->metaCast("IOHIDEvent")) any |= mark(child);
            }
            if (any) {
                const uint32_t mask = static_cast<uint32_t>(call<int32_t, uint32_t, IOOptionBits>(event, kGetInteger, kMask, 0));
                call<void, uint32_t, int32_t, IOOptionBits>(event, kSetInteger, kMask, static_cast<int32_t>(mask | kFromEdgeTip), 0);
            }
        } else if (!children) {
            mark(event);
        }
    }
    reinterpret_cast<void (*)(IOService *, OSObject *, IOOptionBits)>(originalDispatch)(self, event, options);
}

static void install(IOService *driver) {
    if (!driver || originalDispatch) return;
    uintptr_t **vptr = reinterpret_cast<uintptr_t **>(driver);
    uintptr_t *orig = *vptr;
    if (!orig || !orig[kDispatch]) return;
    for (unsigned i = 0; i < kSlots; ++i) wrappedVtable[i] = orig[i];
    originalDispatch = orig[kDispatch];
    wrappedVtable[kDispatch] = reinterpret_cast<uintptr_t>(&dispatch);
    __atomic_store_n(vptr, wrappedVtable, __ATOMIC_RELEASE);
}
}  // namespace edge

extern "C" void native_hid_live_checkpoint(IOService *device) {
    // On the existing post-IOBSD thread, wait for this device's own matching
    // chain. Never change the candidate provider or its pre-match usage.
    __atomic_store_n(&g_nuwa_hid_device, OSDynamicCast(NuwaHidStandin, device), __ATOMIC_RELEASE);
    for (unsigned i = 0; i < 500; ++i) {
        IOService *interface = registeredChild(device, "IOHIDInterface");
        if (interface) {
            IOService *driver = registeredChild(interface, "IOHIDEventDriver");
            if (!driver) {
                driver = registeredChild(interface, "AppleMultitouchHIDService");
            }
            if (!driver) {
                driver = registeredChild(interface, "IOService");
            }
            if (driver) {
                const char *dcls = driver->getMetaClass() ? driver->getMetaClass()->getClassName() : "-";
                OSString *duc = OSDynamicCast(OSString, driver->getProperty("IOUserClientClass"));
                OSBoolean *dhss = OSDynamicCast(OSBoolean, driver->getProperty("HIDServiceSupport"));
                copy_diag_str(nuwa_hid_child_cls, dcls);
                copy_diag_str(nuwa_hid_uc_cls, duc ? duc->getCStringNoCopy() : "-");
                __atomic_store_n(&nuwa_hid_hss, dhss ? (dhss->getValue() ? 1 : 0) : -1, __ATOMIC_RELAXED);
                logServiceChildren(device, "dev");
                logServiceChildren(interface, "iface");
                bool published = publishDigitizer(driver) && publishDigitizer(interface);
                if (published && g_nuwa_hid_kbd_first && driver->metaCast("IOHIDEventDriver")) {
                    edge::install(driver);
                }
                __atomic_store_n(&nuwa_hid_stage, published ? 5u : 7u, __ATOMIC_RELEASE);
                driver->release();
                interface->release();
                native_hid_input_observed(5, published ? kIOReturnSuccess : kIOReturnError);
                if (published && g_nuwa_hid_rpt_optin) {
                    (void)nuwa_hid_send_1finger(true, 0x4000, 0x5800, 1, 1);
                    IOSleep(10);
                    (void)nuwa_hid_send_1finger(false, 0x4000, 0x5800, 1, 0);
                    IOLog("NuwaHidStandin: rpt ok=%u off=%u err=%u last=%#x\n",
                          nuwa_hid_rpt_ok, nuwa_hid_rpt_offline, nuwa_hid_rpt_err,
                          nuwa_hid_rpt_last_err);
                }
                return;
            }
            interface->release();
        }
        IOSleep(10);
    }
    logServiceChildren(device, "timeout-dev");
    __atomic_store_n(&nuwa_hid_stage, 6u, __ATOMIC_RELAXED);
    native_hid_input_observed(5, kIOReturnTimeout);
}

extern "C" void nuwa_hid_standin_probe() {
    unsigned enabled = 1;
    (void)PE_parse_boot_argn("nuwa-hid-standin", &enabled, sizeof(enabled));
    if (enabled == 0)
        return;
    if (!g_nuwa_hid_lock) g_nuwa_hid_lock = IOLockAlloc();
    __atomic_store_n(&nuwa_hid_stage, 1u, __ATOMIC_RELAXED);
    kern_return_t status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOHIDFamily");
    if (!status)
        status = OSKext::loadKextWithIdentifier("com.apple.iokit.IOHIDEventDriver",
            true, false, kOSKextExcludeNone, kOSKextExcludeNone, nullptr);
    if (status || !classReady("IOHIDDevice", sizeof(IOHIDDevice)) ||
        !classReady("IOHIDInterface") || !classReady("IOHIDEventDriver")) {
        __atomic_store_n(&nuwa_hid_stage, 7u, __ATOMIC_RELAXED);
        native_hid_input_observed(1, status ? status : kIOReturnNotReady);
        return;
    }
    OSDictionary *match = IOService::serviceMatching("IOHIDResource");
    IOService *resource = match ? IOService::waitForMatchingService(match, 5000000000ULL) : nullptr;
    OSSafeReleaseNULL(match);
    if (!resource) {
        __atomic_store_n(&nuwa_hid_stage, 2u, __ATOMIC_RELAXED);
        native_hid_input_observed(2, kIOReturnTimeout); return;
    }

    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) {
        __atomic_store_n(&nuwa_hid_stage, 7u, __ATOMIC_RELAXED);
        resource->release();
        native_hid_input_observed(3, kIOReturnError);
        return;
    }
    nuwa_hid_static_init();
    status = OSMetaClass::postModLoad(handle);
    if (status) {
        __atomic_store_n(&nuwa_hid_stage, 7u, __ATOMIC_RELAXED);
        resource->release();
        native_hid_input_observed(3, status);
        return;
    }
    IOService *device = new NuwaHidStandin;
    bool attached = device && device->init() && device->attach(resource);
    if (attached) __atomic_store_n(&nuwa_hid_stage, 3u, __ATOMIC_RELAXED);
    bool started = attached && device->start(resource);
    __atomic_store_n(&nuwa_hid_stage, started ? 4u : 7u, __ATOMIC_RELAXED);
    if (!started) {
        if (attached) device->detach(resource);
        OSSafeReleaseNULL(device);
    }
    resource->release();
    native_hid_input_observed(4, started ? kIOReturnSuccess : kIOReturnError);
    // Keep the attachment for the diagnostic boot. Matching is not proof
    // that SpringBoard consumes this service.
    if (started) native_hid_live_checkpoint(device);
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Mutually exclusive offline probes: unchanged target keystore loading, or
// ephemeral notification-only service. Neither supplies keys or unlock state.
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLocks.h>
#include <libkern/c++/OSKext.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <mach/kmod.h>
#include "NuwaPasscodeEscapePolicy.h"
#if defined(KERNEL) && !defined(NATIVE_AKS_HOST_TEST) && __has_include("NativeKeyStoreKeybagFile.h")
#include <libkern/OSAtomic.h>
#include "NativeKeyStoreKeybagFile.h"
#define NUWA_HAVE_AKS_KEYBAG_FILE 1
#endif
extern kmod_info_t g_kernel_kmod_info;
extern "C" void native_keyevents_static_init(void) __asm__("__GLOBAL__sub_I_NativeKeyStoreEvents.cpp");
extern "C" IOService *native_keyevents_allocate(void);
extern "C" void nuwa_acm_probe(void);
extern "C" void nuwa_acm_force_reset(void) __attribute__((weak_import));
extern "C" int32_t native_aks_keybag_load_slots(const uint8_t *slot0, const uint8_t *slot1) __attribute__((weak_import));
extern "C" void native_aks_query_keybag_state(bool *hasPasscodeOut, bool *lockedOut,
                                              uint32_t *failedOut, uint32_t *blockedSecOut)
    __attribute__((weak_import));
extern "C" void native_aks_keybag_ensure_loaded(void);
extern "C" int native_aks_keybag_enabled(void);
#ifdef NUWA_HAVE_AKS_KEYBAG_FILE
extern "C" volatile dev_t native_owner_data_device;
extern "C" volatile int native_owner_data_stage;
extern "C" volatile int native_owner_data_status;
#endif
extern "C" {
volatile uint32_t native_keyevents_stage, native_keyevents_refused_opens;
volatile int native_keyevents_status = -1;
volatile uint64_t native_keyevents_service;
void native_keyevents_open_refused(void) {
    native_keyevents_refused_opens = native_keyevents_refused_opens + 1;
}
// aks=1: the owned AppleKeyStore answers the state queries (no passcode, nothing locked); counters feed the diagnostic
// page's extension rows (slots 0-1): opens/calls, then selector:count per selector seen ('e' = the last answer was an error).
extern char boot_progress_ext[8][48];
volatile uint32_t native_aks_opens, native_aks_calls;
static volatile uint32_t aks_count[192];
static volatile int32_t aks_rc[192];
struct AksTraceEntry {
    uint32_t sel;
    uint32_t in_cnt;
    int32_t rc;
};
static volatile uint32_t aks_err_wr;
static AksTraceEntry aks_err_ring[8];
static volatile uint32_t aks_pw_wr;
static AksTraceEntry aks_pw_ring[8];
bool native_aks_state_enabled(void) {
    static int cached = -1;
    if (cached < 0) {
        unsigned value = 0;
        cached = PE_parse_boot_argn("aks", &value, sizeof(value)) && value == 1;
    }
    return cached == 1;
}
// aks-sls=<n> overrides the reported lock state only when no persistent passcode is set
// (default 3 = MobileKeyBag's "no passcode"). When pw=1, always reflect real lock state.
uint32_t native_aks_lock_state(void) {
    static int bootArgCached = -2;
    if (bootArgCached == -2) {
        unsigned value = 0;
        if (PE_parse_boot_argn("aks-sls", &value, sizeof(value)) && value <= 7) {
            bootArgCached = (int)value;
        } else {
            bootArgCached = -1;
        }
    }
    int hasPw = 0, isLocked = 0;
    if (native_aks_keybag_enabled() > 0 && &native_aks_query_keybag_state) {
        native_aks_keybag_ensure_loaded();
        bool hp = false, lk = false;
        native_aks_query_keybag_state(&hp, &lk, nullptr, nullptr);
        hasPw = hp ? 1 : 0;
        isLocked = lk ? 1 : 0;
    }
    return nuwa_aks_resolve_sls(hasPw, isLocked, bootArgCached >= 0 ? 1 : 0,
                                bootArgCached >= 0 ? (uint32_t)bootArgCached : 0u);
}
static void aks_publish(void) {
    // Slot 0: counters; slot 1: selector:count tokens ('e' = the last answer was an error). Slots 2-3 belong to the Data store.
    char row[48];
    unsigned used = 0;
    row[0] = 0;
    for (unsigned sel = 0; sel < 192; ++sel) {
        if (!aks_count[sel]) continue;
        char token[16];
        int n = snprintf(token, sizeof token, "%u:%u%s ", sel, aks_count[sel], aks_rc[sel] ? "e" : "");
        if (n <= 0 || used + (unsigned)n > 46) break;
        memcpy(row + used, token, (size_t)n + 1);
        used += (unsigned)n;
    }
    char head[48];
    snprintf(head, sizeof head, "AKS opens=%u calls=%u", native_aks_opens, native_aks_calls);
    for (unsigned i = 0; i < 47; ++i) boot_progress_ext[0][i] = head[i] ? head[i] : ' ';
    boot_progress_ext[0][47] = 0;
    unsigned i = 0;
    for (; i < 47 && row[i]; ++i) boot_progress_ext[1][i] = row[i];
    for (; i < 47; ++i) boot_progress_ext[1][i] = ' ';
    boot_progress_ext[1][47] = 0;
}
// The identity that keys software wrapping. Zero when the platform has none, which fails wrapping.
size_t native_aks_device_id(uint8_t *out, size_t capacity) {
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    OSData *id = chosen ? OSDynamicCast(OSData, chosen->getProperty("unique-chip-id")) : nullptr;
    size_t n = 0;
    if (id && id->getLength() >= 8 && id->getLength() <= capacity) {
        const uint8_t *bytes = static_cast<const uint8_t *>(id->getBytesNoCopy());
        bool nonzero = false;
        for (unsigned i = 0; i < id->getLength(); ++i) { out[i] = bytes[i]; nonzero |= bytes[i] != 0; }
        if (nonzero) n = id->getLength();
    }
    if (chosen) chosen->release();
    return n;
}
static IOLock *gAksKbLock = nullptr;
static volatile uint32_t gKeybagLoaded = 0u; /* 0=unloaded, 1=loaded, 2=fatal */
static volatile int32_t gKeybagLoadErr = -1;
static volatile uint32_t gForcePasscodeReset = 0u;
#ifndef NUWA_HAVE_AKS_KEYBAG_FILE
static uint8_t gAksKbSlots[2][4096];
#endif

static IOLock *keybag_lock_get(void) {
    IOLock *lk = __atomic_load_n(&gAksKbLock, __ATOMIC_ACQUIRE);
    if (lk) return lk;
    IOLock *fresh = IOLockAlloc();
    if (!fresh) return nullptr;
    IOLock *expected = nullptr;
    if (!__atomic_compare_exchange_n(&gAksKbLock, &expected, fresh, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        IOLockFree(fresh);
        return expected;
    }
    return fresh;
}

static bool keybag_data_ready(void) {
#ifdef NUWA_HAVE_AKS_KEYBAG_FILE
    return native_owner_data_stage >= 4 && native_owner_data_status == 0 &&
           native_owner_data_device != NODEV;
#else
    return false;
#endif
}

int native_aks_keybag_enabled(void) {
    unsigned off = 0u;
    if (PE_parse_boot_argn("aks-keybag", &off, sizeof(off)) && off == 0u) return 0;
    return native_aks_state_enabled() ? 1 : 0;
}
int native_aks_passcode_reset(void) {
    if (__atomic_load_n(&gForcePasscodeReset, __ATOMIC_ACQUIRE) != 0u) return 1;
    unsigned nopin = 0u, reset = 0u;
    (void)PE_parse_boot_argn("nopin", &nopin, sizeof(nopin));
    (void)PE_parse_boot_argn("passcode-reset", &reset, sizeof(reset));
    return nuwa_passcode_escape_requested(nopin ? 1 : 0, reset ? 1 : 0);
}
uint64_t native_aks_keybag_now_seconds(void) {
    clock_sec_t sec = 0;
    clock_nsec_t nsec = 0;
    clock_get_system_nanotime(&sec, &nsec);
    return static_cast<uint64_t>(sec);
}
void *native_aks_keybag_alloc_scratch(size_t bytes) {
    return (bytes > 0u && bytes <= 32u * 1024u * 1024u) ? IOMallocData(bytes) : nullptr;
}
void native_aks_keybag_free_scratch(void *ptr, size_t bytes) {
    if (!ptr) return;
    if (bytes > 0u) {
        volatile uint8_t *p = static_cast<volatile uint8_t *>(ptr);
        for (size_t i = 0u; i < bytes; ++i) p[i] = 0u;
    }
    IOFreeData(ptr, bytes);
}
void native_aks_keybag_lock(void) {
    if (IOLock *lk = keybag_lock_get()) IOLockLock(lk);
}
void native_aks_keybag_unlock(void) {
    if (IOLock *lk = __atomic_load_n(&gAksKbLock, __ATOMIC_ACQUIRE)) IOLockUnlock(lk);
}
extern "C" int nuwa_xnu_copyin(uint64_t uaddr, void *kaddr, size_t len) __asm__("_copyin") __attribute__((weak_import));
int native_aks_keybag_copyin(uint64_t uaddr, void *dst, size_t len) {
    if (!dst || len == 0u) return 0;
    if (!&nuwa_xnu_copyin) return 14; /* EFAULT */
    return nuwa_xnu_copyin(uaddr, dst, len);
}
bool native_aks_keybag_write_slot(uint32_t slotIndex, const uint8_t slotData[4096]) {
    if (slotIndex > 1u || !slotData) return false;
#ifdef NUWA_HAVE_AKS_KEYBAG_FILE
    if (!keybag_data_ready()) return false;
    return unixnu::aks_keybag_file::writeSlot(native_owner_data_device, slotIndex, slotData) == 0;
#else
    memcpy(gAksKbSlots[slotIndex], slotData, 4096u);
    return true;
#endif
}

static void native_aks_keybag_try_load(void) {
#ifdef NUWA_HAVE_AKS_KEYBAG_FILE
    if (__atomic_load_n(&gKeybagLoaded, __ATOMIC_ACQUIRE) != 0u) return;
    if (native_aks_keybag_enabled() <= 0 || !&native_aks_keybag_load_slots || !keybag_data_ready()) return;
    uint32_t expected = 0u;
    if (!__atomic_compare_exchange_n(&gKeybagLoaded, &expected, 1u, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    constexpr size_t kDual = unixnu::aks_keybag::kDualSlotBytes;
    uint8_t *buf = static_cast<uint8_t *>(IOMallocData(kDual));
    if (!buf) {
        __atomic_store_n(&gKeybagLoaded, 0u, __ATOMIC_RELEASE);
        return;
    }
    memset(buf, 0, kDual);
    int err = unixnu::aks_keybag_file::loadDualSlots(native_owner_data_device, buf);
    __atomic_store_n(&gKeybagLoadErr, err, __ATOMIC_RELEASE);
    if (err == 0 || err == ENOENT) {
        (void)native_aks_keybag_load_slots(buf, buf + unixnu::aks_keybag::kSlotSize);
    } else {
        __atomic_store_n(&gKeybagLoaded, 2u, __ATOMIC_RELEASE);
    }
    native_aks_keybag_free_scratch(buf, kDual);
#endif
}

void native_aks_keybag_ensure_loaded(void) {
    native_aks_keybag_try_load();
}

uint32_t native_aks_keybag_diag_state(int32_t *errOut) {
    if (errOut) *errOut = __atomic_load_n(&gKeybagLoadErr, __ATOMIC_ACQUIRE);
#ifdef NUWA_HAVE_AKS_KEYBAG_FILE
    return __atomic_load_n(&gKeybagLoaded, __ATOMIC_ACQUIRE);
#else
    return 9u;
#endif
}

void native_aks_keybag_force_reset(void) {
    if (&native_aks_keybag_load_slots) {
        uint8_t *zeros = static_cast<uint8_t *>(IOMallocData(8192u));
        if (zeros) {
            memset(zeros, 0, 8192u);
            __atomic_store_n(&gForcePasscodeReset, 1u, __ATOMIC_RELEASE);
            (void)native_aks_keybag_load_slots(zeros, zeros + 4096u);
            __atomic_store_n(&gForcePasscodeReset, 0u, __ATOMIC_RELEASE);
            native_aks_keybag_free_scratch(zeros, 8192u);
        }
    }
    __atomic_store_n(&gKeybagLoaded, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&gKeybagLoadErr, 0, __ATOMIC_RELEASE);
    if (&nuwa_acm_force_reset) nuwa_acm_force_reset();
}

void native_aks_opened(void) {
    native_aks_opens = native_aks_opens + 1;
    native_aks_keybag_try_load();
    aks_publish();
}
void native_aks_call(uint32_t selector, int32_t result) {
    native_aks_keybag_try_load();
    native_aks_calls = native_aks_calls + 1;
    if (selector < 192) { aks_count[selector] = aks_count[selector] + 1; aks_rc[selector] = result; }
    aks_publish();
}
void native_aks_call_detail(uint32_t selector, uint32_t scalar_in_count, uint64_t scalar_in0, int32_t result) {
    (void)scalar_in0;
    if (result != 0) {
        uint32_t idx = __atomic_fetch_add(&aks_err_wr, 1u, __ATOMIC_RELAXED) & 7u;
        __atomic_store_n(&aks_err_ring[idx].sel, selector, __ATOMIC_RELAXED);
        __atomic_store_n(&aks_err_ring[idx].in_cnt, scalar_in_count, __ATOMIC_RELAXED);
        __atomic_store_n(&aks_err_ring[idx].rc, result, __ATOMIC_RELAXED);
    }
    if (selector == 3u || selector == 6u || selector == 8u || selector == 9u ||
        selector == 15u || selector == 30u || selector == 32u || selector == 42u ||
        selector == 88u || selector == 105u) {
        uint32_t idx = __atomic_fetch_add(&aks_pw_wr, 1u, __ATOMIC_RELAXED) & 7u;
        __atomic_store_n(&aks_pw_ring[idx].sel, selector, __ATOMIC_RELAXED);
        __atomic_store_n(&aks_pw_ring[idx].in_cnt, scalar_in_count, __ATOMIC_RELAXED);
        __atomic_store_n(&aks_pw_ring[idx].rc, result, __ATOMIC_RELAXED);
    }
}
void nuwa_aks_err_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    size_t used = 0u;
    int n = snprintf(buf, cap, "AKS_ERR");
    if (n > 0) used = (size_t)n;
    uint32_t ew = __atomic_load_n(&aks_err_wr, __ATOMIC_RELAXED);
    uint32_t ecnt = ew < 8u ? ew : 8u;
    for (uint32_t i = 0u; i < ecnt && used + 24u < cap; ++i) {
        uint32_t idx = (ew - ecnt + i) & 7u;
        n = snprintf(buf + used, cap - used, " %u:%x/%u",
                     __atomic_load_n(&aks_err_ring[idx].sel, __ATOMIC_RELAXED),
                     (unsigned)__atomic_load_n(&aks_err_ring[idx].rc, __ATOMIC_RELAXED),
                     __atomic_load_n(&aks_err_ring[idx].in_cnt, __ATOMIC_RELAXED));
        if (n > 0) used += (size_t)n;
    }
    n = snprintf(buf + used, cap - used, "\r\nAKS_PW ");
    if (n > 0) used += (size_t)n;
    uint32_t pw = __atomic_load_n(&aks_pw_wr, __ATOMIC_RELAXED);
    uint32_t pcnt = pw < 8u ? pw : 8u;
    for (uint32_t i = 0u; i < pcnt && used + 24u < cap; ++i) {
        uint32_t idx = (pw - pcnt + i) & 7u;
        n = snprintf(buf + used, cap - used, " %u:%x/%u",
                     __atomic_load_n(&aks_pw_ring[idx].sel, __ATOMIC_RELAXED),
                     (unsigned)__atomic_load_n(&aks_pw_ring[idx].rc, __ATOMIC_RELAXED),
                     __atomic_load_n(&aks_pw_ring[idx].in_cnt, __ATOMIC_RELAXED));
        if (n > 0) used += (size_t)n;
    }
    if (used + 2u < cap) {
        buf[used++] = '\r';
        buf[used++] = '\n';
        buf[used] = '\0';
    }
}
static void native_keyevents_probe(void) {
    unsigned enabled = 0, original = 0;
    if (!PE_parse_boot_argn("offline-key-events", &enabled, sizeof(enabled)) || enabled != 1 ||
        native_keyevents_stage) return;
    native_keyevents_stage = 1;
    PE_parse_boot_argn("offline-keystore", &original, sizeof(original));
    native_keyevents_status = kIOReturnNotPermitted;
    // An explicit plane requires a path without a second plane prefix.
    IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
    if (!chosen) { native_keyevents_status = kIOReturnNoDevice; return; }
    OSData *data = chosen ? OSDynamicCast(OSData, chosen->getProperty("ephemeral-storage")) : nullptr;
    uint32_t ephemeral = 0;
    if (data && data->getLength() == sizeof(ephemeral))
        memcpy(&ephemeral, data->getBytesNoCopy(), sizeof(ephemeral));
    OSSafeReleaseNULL(chosen);
    // A persistent Data store (no ephemeral-storage) still has no SEP: aks keeps the owned service for it.
    if ((ephemeral != 1 && !native_aks_state_enabled()) || original) return;
    const OSSymbol *name = OSSymbol::withCString("AppleKeyStore");
    bool absent = name && !OSMetaClass::getMetaClassWithName(name);
    OSSafeReleaseNULL(name);
    if (!absent) return;
    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return;
    native_keyevents_static_init();
    native_keyevents_status = OSMetaClass::postModLoad(handle);
    if (native_keyevents_status) return;
    native_keyevents_stage = 2;
    IOService *service = native_keyevents_allocate();
    bool initialized = service && service->init();
    bool attached = initialized && service->attach(provider);
    bool started = attached && service->start(provider);
    if (!started) {
        if (attached) service->detach(provider);
        OSSafeReleaseNULL(service);
        native_keyevents_status = kIOReturnError;
        return;
    }
    native_keyevents_service = (uintptr_t)service;
    native_keyevents_status = kIOReturnSuccess;
    native_keyevents_stage = 3;
    if (native_aks_state_enabled()) {
        if (!gAksKbLock) gAksKbLock = IOLockAlloc();
        nuwa_acm_probe();
    }
}
volatile uint32_t native_keystore_stage;
volatile int native_keystore_load_status = -1;
volatile uint64_t native_keystore_service;
volatile uint32_t native_keystore_class_size;
__attribute__((noinline)) void native_keystore_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
}
void native_keystore_probe(void) {
    native_keyevents_probe();
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("offline-keystore", &enabled, sizeof(enabled)) || enabled != 1 ||
        native_keystore_stage) return;
    native_keystore_stage = 1;
    native_keystore_load_status = OSKext::loadKextWithIdentifier(
        "com.apple.driver.AppleSEPKeyStore", true, false,
        kOSKextExcludeNone, kOSKextExcludeNone, nullptr);
    native_keystore_stage = 2;
    if (!native_keystore_load_status) {
        OSDictionary *matching = IOService::serviceMatching("AppleKeyStore");
        IOService *service = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
        native_keystore_service = (uintptr_t)service;
        if (service) native_keystore_class_size = service->getMetaClass()->getClassSize();
        OSSafeReleaseNULL(service);
        OSSafeReleaseNULL(matching);
    }
    native_keystore_stage = 3;
    native_keystore_checkpoint();
}
}

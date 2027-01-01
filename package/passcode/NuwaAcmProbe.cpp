// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * NuwaAcmProbe.cpp — Minimal AppleCredentialManager IOKit service & UserClient
 * for nuwa (SM8550 / iOS 18.6.2 22G100, #21).
 *
 * Implements ACMLib selector-0 ('DRCS' v2) over IOConnectCallStructMethod using
 * NuwaAcmCore.h, and attaches "no-effaceable-storage" on IODeviceTree:/defaults
 * so keybagd saves /private/var/keybags/systembag.kb without AppleEffaceableStorage.
 *
 * Does NOT touch existing AppleKeyStore / NativeKeyStoreEvents Keychain wrapping.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <string.h>

#include "NuwaAcmCore.h"
#include "NuwaPasscodeCore.h"

extern "C" void read_random(void *buffer, unsigned int numBytes);
extern "C" void nuwa_acm_probe(void);
extern "C" void nuwa_acm_force_reset(void);
extern "C" int nuwa_acm_lookup_passphrase(const uint8_t handle16[16], int prefer_new_data,
                                          uint8_t *out, size_t out_cap, size_t *out_len);
extern "C" void nuwa_acm_status_row(char *buf, size_t cap);
extern "C" void native_aks_keybag_ensure_loaded(void) __attribute__((weak_import));
extern "C" uint32_t native_aks_keybag_diag_state(int32_t *errOut) __attribute__((weak_import));
extern "C" void native_aks_query_keybag_state(bool *hasPasscodeOut, bool *lockedOut,
                                              uint32_t *failedOut, uint32_t *blockedSecOut)
    __attribute__((weak_import));
extern "C" int32_t native_aks_verify_passcode_kernel(const uint8_t *passcode, size_t len)
    __attribute__((weak_import));

namespace {

constexpr size_t kAcmWireMax = 4096u;

IOLock *gAcmLock = nullptr;
NuwaAcmState *gAcmState = nullptr;
volatile uint32_t gAcmStarted = 0u;
volatile uint32_t gAcmOpens = 0u;
volatile uint32_t gAcmCalls = 0u;
volatile int32_t gAcmLastRc = 0;
volatile uint32_t gNoEffaceableAttached = 0u;
volatile uint32_t gAcmLastCmd = 0u, gAcmLastVer = 0u, gAcmLastInLen = 0u, gAcmLastOutCap = 0u, gAcmDescMask = 0u;

int acmHasPasscode(void *) {
    if (&native_aks_keybag_ensure_loaded) native_aks_keybag_ensure_loaded();
    if (&native_aks_query_keybag_state) {
        bool hasPw = false;
        native_aks_query_keybag_state(&hasPw, nullptr, nullptr, nullptr);
        return hasPw ? 1 : 0;
    }
    return 0;
}

int acmVerifyPasscode(void *, const uint8_t *pw, size_t len) {
    if (&native_aks_keybag_ensure_loaded) native_aks_keybag_ensure_loaded();
    if (&native_aks_verify_passcode_kernel && pw && len > 0u) {
        return native_aks_verify_passcode_kernel(pw, len) == 0 ? 1 : 0;
    }
    return 0;
}

void acmFillRandom(void *, uint8_t *buf, size_t len) {
    if (buf && len > 0u) read_random(buf, static_cast<unsigned int>(len));
}

const NuwaAcmCallbacks kAcmCallbacks = {
    acmHasPasscode,
    acmVerifyPasscode,
    acmFillRandom,
};

void ensureNoEffaceableStorage(void) {
    IORegistryEntry *defaults = IORegistryEntry::fromPath("/defaults", gIODTPlane);
    if (!defaults) {
        IORegistryEntry *root = IORegistryEntry::fromPath("/", gIODTPlane);
        if (!root) return;
        defaults = new IORegistryEntry;
        if (!defaults || !defaults->init(static_cast<OSDictionary *>(nullptr))) {
            if (defaults) defaults->release();
            root->release();
            return;
        }
        defaults->setName("defaults", gIODTPlane);
        bool ok = defaults->attachToParent(root, gIODTPlane);
        root->release();
        if (!ok) {
            defaults->release();
            return;
        }
    }
    if (!defaults->getProperty("no-effaceable-storage")) {
        OSData *val = OSData::withBytes(nullptr, 0);
        if (val) {
            if (defaults->setProperty("no-effaceable-storage", val)) {
                __atomic_store_n(&gNoEffaceableAttached, 1u, __ATOMIC_RELEASE);
            }
            val->release();
        }
    } else {
        __atomic_store_n(&gNoEffaceableAttached, 1u, __ATOMIC_RELEASE);
    }
    defaults->release();
}

} // namespace

class AppleCredentialManager : public IOService {
    OSDeclareDefaultStructors(AppleCredentialManager);
public:
    virtual bool start(IOService *provider) override;
};

class AppleCredentialManagerUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AppleCredentialManagerUserClient);
public:
    virtual bool initWithTask(task_t owningTask, void *securityToken, UInt32 type,
                              OSDictionary *properties) override;
    virtual IOReturn clientClose(void) override;
    virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args,
                                    IOExternalMethodDispatch *dispatch, OSObject *target,
                                    void *reference) override;
};

OSDefineMetaClassAndStructors(AppleCredentialManager, IOService);
OSDefineMetaClassAndStructors(AppleCredentialManagerUserClient, IOUserClient);

bool AppleCredentialManager::start(IOService *provider) {
    if (!IOService::start(provider)) return false;
    setProperty(kIOUserClientClassKey, "AppleCredentialManagerUserClient");
    registerService();
    return true;
}

bool AppleCredentialManagerUserClient::initWithTask(task_t owningTask, void *securityToken,
                                                    UInt32 type, OSDictionary *properties) {
    if (!IOUserClient::initWithTask(owningTask, securityToken, type, properties)) return false;
    __atomic_fetch_add(&gAcmOpens, 1u, __ATOMIC_RELAXED);
    return true;
}

IOReturn AppleCredentialManagerUserClient::clientClose(void) {
    terminate();
    return kIOReturnSuccess;
}

IOReturn AppleCredentialManagerUserClient::externalMethod(uint32_t selector,
                                                          IOExternalMethodArguments *args,
                                                          IOExternalMethodDispatch *,
                                                          OSObject *, void *) {
    if (!args || selector != 0u) return kIOReturnUnsupported;
    if (!gAcmLock || !gAcmState) return static_cast<IOReturn>(NUWA_ACM_COMM_ERROR);

    const uint8_t *inBuf = static_cast<const uint8_t *>(args->structureInput);
    const size_t inLen = static_cast<size_t>(args->structureInputSize);
    uint8_t *outBuf = static_cast<uint8_t *>(args->structureOutput);
    const size_t outCap = static_cast<size_t>(args->structureOutputSize);
    if (!inBuf || inLen < 8u || inLen > kAcmWireMax) {
        __atomic_store_n(&gAcmLastInLen, static_cast<uint32_t>(inLen), __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmLastOutCap, static_cast<uint32_t>(outCap), __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmDescMask,
                         (args->structureInputDescriptor ? 1u : 0u) |
                         (args->structureOutputDescriptor ? 2u : 0u),
                         __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmLastRc, NUWA_ACM_INVALID_PARAM, __ATOMIC_RELAXED);
        return static_cast<IOReturn>(NUWA_ACM_INVALID_PARAM);
    }

    size_t outLen = 0u;
    uint8_t scratch[1024];
    uint8_t *dst = (outBuf && outCap <= sizeof(scratch)) ? scratch : outBuf;
    const size_t dstCap = outCap;

    IOLockLock(gAcmLock);
    int32_t rc = nuwa_acm_dispatch(gAcmState, &kAcmCallbacks, nullptr,
                                   inBuf, inLen, dst, dstCap, &outLen);
    IOLockUnlock(gAcmLock);

    if (outBuf && dst == scratch && outLen > 0u && outLen <= outCap) {
        memcpy(outBuf, scratch, outLen);
    }
    if (outBuf) {
        args->structureOutputSize = static_cast<uint32_t>(outLen <= outCap ? outLen : 0u);
    }
    __atomic_fetch_add(&gAcmCalls, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&gAcmLastRc, rc, __ATOMIC_RELAXED);
    if (rc < 0) {
        __atomic_store_n(&gAcmLastCmd, inBuf[4], __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmLastVer, inBuf[7], __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmLastInLen, static_cast<uint32_t>(inLen), __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmLastOutCap, static_cast<uint32_t>(outCap), __ATOMIC_RELAXED);
        __atomic_store_n(&gAcmDescMask,
                         (args->structureInputDescriptor ? 1u : 0u) |
                         (args->structureOutputDescriptor ? 2u : 0u),
                         __ATOMIC_RELAXED);
    }
    return static_cast<IOReturn>(rc);
}

extern "C" void nuwa_acm_probe(void) {
    if (__atomic_exchange_n(&gAcmStarted, 1u, __ATOMIC_ACQ_REL) != 0u) return;
    ensureNoEffaceableStorage();
    const OSSymbol *sym = OSSymbol::withCString("AppleCredentialManager");
    bool exists = sym && OSMetaClass::getMetaClassWithName(sym) != nullptr;
    if (sym) sym->release();
    if (!exists) return;

    gAcmLock = IOLockAlloc();
    gAcmState = static_cast<NuwaAcmState *>(IOMallocData(sizeof(NuwaAcmState)));
    if (!gAcmLock || !gAcmState) return;
    nuwa_acm_init(gAcmState);

    IOService *provider = IOService::getResourceService();
    if (!provider) return;
    AppleCredentialManager *svc = OSTypeAlloc(AppleCredentialManager);
    if (!svc) return;
    if (!svc->init() || !svc->attach(provider) || !svc->start(provider)) {
        svc->detach(provider);
        svc->release();
        return;
    }
    svc->release();
}

extern "C" void nuwa_acm_force_reset(void) {
    if (gAcmLock && gAcmState) {
        IOLockLock(gAcmLock);
        nuwa_acm_init(gAcmState);
        IOLockUnlock(gAcmLock);
    }
}

extern "C" int nuwa_acm_lookup_passphrase(const uint8_t handle16[16], int prefer_new_data,
                                          uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!gAcmLock || !gAcmState || !handle16 || !out || out_cap == 0u || !out_len) return 0;
    IOLockLock(gAcmLock);
    int hit = nuwa_acm_lookup_passphrase_in_state(gAcmState, handle16, prefer_new_data,
                                                  out, out_cap, out_len);
    IOLockUnlock(gAcmLock);
    return hit;
}

extern "C" void nuwa_acm_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    int32_t kbErr = -1;
    uint32_t kbSt = &native_aks_keybag_diag_state ? native_aks_keybag_diag_state(&kbErr) : 0u;
    snprintf(buf, cap, "ACM  st=%u opens=%u calls=%u last=%d c=%u v=%u i=%u o=%u d=%u kb=%u/%d pw=%d nes=%u",
             __atomic_load_n(&gAcmStarted, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmOpens, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmCalls, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastRc, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastCmd, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastVer, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastInLen, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastOutCap, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmDescMask, __ATOMIC_RELAXED),
             kbSt, kbErr, acmHasPasscode(nullptr),
             __atomic_load_n(&gNoEffaceableAttached, __ATOMIC_RELAXED));
}

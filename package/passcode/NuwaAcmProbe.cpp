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
extern "C" void nuwa_acm_status_row(char *buf, size_t cap);
extern "C" void native_aks_query_keybag_state(bool *hasPasscodeOut, bool *lockedOut,
                                              uint32_t *failedOut, uint32_t *blockedSecOut)
    __attribute__((weak_import));
extern "C" int32_t native_aks_verify_passcode_kernel(const uint8_t *passcode, size_t len)
    __attribute__((weak_import));

namespace {

constexpr size_t kAcmWireMax = 4096u;

IOLock *gAcmLock = nullptr;
NuwaAcmState *gAcmState = nullptr;
NuwaAksState *gAksPasscodeState = nullptr;
volatile uint32_t gAcmStarted = 0u;
volatile uint32_t gAcmOpens = 0u;
volatile uint32_t gAcmCalls = 0u;
volatile int32_t gAcmLastRc = 0;
volatile uint32_t gAcmLastCmd = 0u, gAcmLastVer = 0u, gAcmLastInLen = 0u, gAcmLastOutCap = 0u, gAcmDescMask = 0u;

int acmHasPasscode(void *) {
    if (&native_aks_query_keybag_state) {
        bool hasPw = false;
        native_aks_query_keybag_state(&hasPw, nullptr, nullptr, nullptr);
        if (hasPw) return 1;
    }
    if (!gAksPasscodeState) return 0;
    return gAksPasscodeState->sys_loaded && gAksPasscodeState->bags[0].in_use &&
           gAksPasscodeState->bags[0].has_passcode ? 1 : 0;
}

int acmVerifyPasscode(void *, const uint8_t *pw, size_t len) {
    if (&native_aks_verify_passcode_kernel && pw && len > 0u) {
        if (native_aks_verify_passcode_kernel(pw, len) == 0) return 1;
    }
    if (!gAksPasscodeState || !gAksPasscodeState->sys_loaded || !gAksPasscodeState->bags[0].in_use ||
        !gAksPasscodeState->bags[0].has_passcode || !pw || len == 0u) return 0;
    uint8_t calc[32];
    const NuwaAksBag *b = &gAksPasscodeState->bags[0];
    nuwa_pbkdf2_sha256(pw, len, b->salt, b->iterations ? b->iterations : NUWA_AKS_PBKDF2_ITERS, calc);
    int ok = nuwa_pc_ct_eq(calc, b->verifier, 32u);
    nuwa_pc_zero(calc, sizeof(calc));
    return ok;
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
    if (!defaults) return;
    if (!defaults->getProperty("no-effaceable-storage")) {
        OSData *val = OSData::withBytes(nullptr, 0);
        if (val) {
            defaults->setProperty("no-effaceable-storage", val);
            val->release();
        }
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
    gAksPasscodeState = static_cast<NuwaAksState *>(IOMallocData(sizeof(NuwaAksState)));
    if (!gAcmLock || !gAcmState || !gAksPasscodeState) return;
    nuwa_acm_init(gAcmState);
    nuwa_aks_init(gAksPasscodeState);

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

extern "C" void nuwa_acm_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    snprintf(buf, cap, "ACM  st=%u opens=%u calls=%u last=%d c=%u v=%u i=%u o=%u d=%u pw=%d",
             __atomic_load_n(&gAcmStarted, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmOpens, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmCalls, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastRc, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastCmd, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastVer, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastInLen, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmLastOutCap, __ATOMIC_RELAXED),
             __atomic_load_n(&gAcmDescMask, __ATOMIC_RELAXED),
             acmHasPasscode(nullptr));
}

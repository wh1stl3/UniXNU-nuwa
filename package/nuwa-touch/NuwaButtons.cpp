// SPDX-License-Identifier: BSD-2-Clause-Patent
// nuwa (SM8550) PMK8550 PON/RESIN (PPID 0x013) + PM8550 GPIO6 (PPID 0x18d) hardware buttons
// -> NuwaHidStandin Consumer Control Report ID 2 (bit 1 Power, bit 2 Vol+, bit 3 Vol-).
// Read-only SPMI PMIC Arbiter v7 observer polling; zero channel writes, zero IRQ/PDC changes.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "FuxiButtonsCore.h"

extern "C" {
#include "BootResetCore.h"
#include <IOKit/IOLocks.h>
IOReturn nuwa_hid_send_buttons(uint8_t mask) __attribute__((weak_import));
extern uint32_t nuwa_hid_stage __attribute__((weak_import));
void nuwa_spmi_lock(void);
void nuwa_spmi_unlock(void);
volatile uint32_t nuwa_btn_mask;
volatile uint32_t nuwa_btn_events;
volatile int32_t nuwa_btn_state;
}

static volatile uint32_t *gNuwaPonObs = nullptr;
static br_arbiter gNuwaPonArb = {};
static int gNuwaPonApid = -1;

namespace {
constexpr uint64_t kSpmiCore = 0x0c400000ULL;
constexpr uint64_t kSpmiCnfg = 0x0c42d000ULL;
constexpr uint64_t kSpmiObs  = 0x0c440000ULL;
constexpr uint32_t kPpidPon  = 0x013u;  // PMK8550 SID 0 pon@1300: bit7 Power, bit6 Vol-
constexpr uint32_t kPpidVolU = 0x18du;  // PM8550  SID 1 gpio6 (0x8d00): bit0 active-low Vol+
constexpr uint8_t  kRegRtSts = 0x10u;

struct Window {
    IOMemoryMap *map = nullptr;
    volatile uint32_t *va = nullptr;
};

bool mapWindow(Window &w, uint64_t base, uint64_t size) {
    IODeviceMemory *m = IODeviceMemory::withRange(base, size);
    w.map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (m) m->release();
    w.va = w.map ? reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}

int findApid(const volatile uint32_t *core, const volatile uint32_t *cnfg,
             uint32_t ppid, uint32_t count, uint8_t ee) {
    int found = -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t map = core[(BR_APID_MAP + 4u * i) / 4u];
        if (map && ((map >> 8) & 0xfffu) == ppid && (cnfg[i] & 7u) == ee) {
            if (found < 0 || (map & (1u << 24))) found = static_cast<int>(i);
        }
    }
    return found;
}

void buttonsWorker(void *, wait_result_t) {
    // Wait until HID stand-in has attached IOHIDEventDriver (stage 5).
    for (unsigned wait = 0; wait < 600; ++wait) {
        if (&nuwa_hid_stage && __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u) break;
        IOSleep(100);
    }

    Window core, cnfg, obs;
    if (!mapWindow(core, kSpmiCore, 0x3000) ||
        !mapWindow(cnfg, kSpmiCnfg, 0x4000) ||
        !mapWindow(obs,  kSpmiObs,  0x80000)) {
        nuwa_btn_state = -1;
        return;
    }

    uint32_t ver = core.va[0];
    uint32_t apids = core.va[BR_FEATURES / 4u] & BR_FEATURES_APIDS_MASK;
    if (ver < BR_VERSION_V7_MIN || ver >= BR_VERSION_V8_MIN || !apids || apids > 1024u) {
        nuwa_btn_state = -2;
        return;
    }

    br_arbiter arb = {core.va, cnfg.va, 0};
    int ponApid = findApid(core.va, cnfg.va, kPpidPon, apids, 0);
    int volApid = findApid(core.va, cnfg.va, kPpidVolU, apids, 0);
    if (ponApid < 0 || volApid < 0) {
        nuwa_btn_state = -3;
        return;
    }
    gNuwaPonArb = arb;
    gNuwaPonApid = ponApid;
    __atomic_store_n(&gNuwaPonObs, obs.va, __ATOMIC_RELEASE);

    nuwa_btn_state = 1;
    FuxiButtonsState st = {};
    uint32_t lastSent = 0;

    for (;;) {
        uint8_t pon = 0, gpio = 1;
        nuwa_spmi_lock();
        bool ok = (br_read8(obs.va, &arb, ponApid, kRegRtSts, &pon) == 0) &&
                  (br_read8(obs.va, &arb, volApid, kRegRtSts, &gpio) == 0);
        nuwa_spmi_unlock();
        uint32_t raw = ok ? fuxi_buttons_decode(pon, gpio) : 0u;
        uint32_t stable = fuxi_buttons_sample(&st, raw, ok, 0u);
        if (stable != lastSent) {
            lastSent = stable;
            __atomic_store_n(&nuwa_btn_mask, stable, __ATOMIC_RELAXED);
            __atomic_fetch_add(&nuwa_btn_events, 1u, __ATOMIC_RELAXED);
            if (&nuwa_hid_send_buttons && &nuwa_hid_stage &&
                __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u) {
                (void)nuwa_hid_send_buttons(static_cast<uint8_t>(stable & 0x0eu));
            }
        }
        IOSleep(4);
    }
}
}  // namespace

static IOLock *gSpmiLock = nullptr;

// Called on boot core with IRQs masked during platform sleep (ShengSleep.cpp):
// strictly read-only check of PMK8550 PON RT_STS (0x10) | INT_LATCHED_STS (0x18) bit 7 (KPDPWR_N).
extern "C" int sheng_buttons_sleep_check(void) {
    volatile uint32_t *obs = __atomic_load_n(&gNuwaPonObs, __ATOMIC_ACQUIRE);
    if (!obs || gNuwaPonApid < 0) return 0;
    uint8_t rt = 0, latched = 0;
    (void)br_read8(obs, &gNuwaPonArb, gNuwaPonApid, 0x10u, &rt);
    (void)br_read8(obs, &gNuwaPonArb, gNuwaPonApid, 0x18u, &latched);
    return ((rt | latched) & 0x80u) != 0u ? 1 : 0;
}

extern "C" void nuwa_spmi_lock(void) {
    if (gSpmiLock) IOLockLock(gSpmiLock);
}

extern "C" void nuwa_spmi_unlock(void) {
    if (gSpmiLock) IOLockUnlock(gSpmiLock);
}

extern "C" void nuwa_buttons_install(void) {
    static int started = 0;
    if (started) return;
    started = 1;
    if (!gSpmiLock) gSpmiLock = IOLockAlloc();
    thread_t thread = THREAD_NULL;
    kern_return_t kr = kernel_thread_start(buttonsWorker, nullptr, &thread);
    if (kr == KERN_SUCCESS && thread != THREAD_NULL) {
        thread_deallocate(thread);
    } else {
        nuwa_btn_state = -4;
    }
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 Pro (nuwa, SM8550) Samsung E6 panel (m2_38_0c_0a_dsc_cmd) probe & 120Hz switcher.
// Boot args (disabled when omitted / =0):
//   nuwa-panel-hz=1   : read-only survey of DSI0 (0xae94000) & INTF_1_TE (0xae36000) registers + TE period.
//   nuwa-panel-hz=120 : send WindowFull + FIX TE ON + Manual 120Hz DCS sequence over DSI0 TPG FIFO
//                       (default via built-in boot args; locked 120Hz, zero slider/idle drop).
//   nuwa-panel-hz=121 : send WindowFull + FIX TE ON + Auto 120-60Hz DCS sequence over DSI0 TPG FIFO.
//   nuwa-panel-hz=122 : brightness-gated peak refresh (opt-in): starts in Auto 120-60Hz and
//                       switches to Manual 60Hz at DBV <= 260 / back to WindowFull+FIX TE+Auto 120-60Hz
//                       at DBV >= 380 with 250ms cooldown in nuwa_panel_level(); requires vsync >= 120.
//   nuwa-te-sync=1    : if DCS succeeds, also halve INTF_TEAR_SYNC_CONFIG_VSYNC low 19-bit VSYNC_COUNT
//                       while in 120Hz mode (restored in 60Hz mode).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/sysctl.h>
#include <stdint.h>
#include "NuwaPanelCore.h"
#include "NuwaPanelLtpoPolicy.h"

// Layout:
//   [0] stage (0 off, 1 surveyed, 2 DCS sent, 3 TE sync adjusted; negative: -1 map fail, -2 DSI0 off, -3 timeout)
//   [1] requested mode (nuwa-panel-hz), [2] nuwa-te-sync
//   [3..7] DSI0 HW_VERSION, CTRL, COMMAND_MODE_DMA_CTRL, TRIG_CTRL, INT_CTRL
//   [8] packets sent, [9] packet timeouts, [10] longest packet (us)
//   [11] TE period before (us), [12] TE period after (us)
//   [13..20] INTF_1_TE before: MDP_VSYNC_SEL, TEAR_CHECK_EN, SYNC_CONFIG_VSYNC, SYNC_CONFIG_HEIGHT,
//                              SYNC_THRESH, START_POS, LINE_COUNT, AUTOREFRESH_CONFIG
//   [21] SYNC_CONFIG_VSYNC after, [22] INT_COUNT_VAL before, [23] INT_COUNT_VAL after,
//   [24] active peak refresh (120/60), [25] refresh DCS switches, [26] last DBV, [27] DBV threshold
extern "C" {
volatile uint32_t nuwa_panel_stats[28] = {};
extern volatile int32_t native_video_stats[24] __attribute__((weak_import));
}

namespace {

inline uint32_t mmioRd(volatile uint32_t *base, uint32_t off) {
    return base[off / 4u];
}

inline void mmioWr(volatile uint32_t *base, uint32_t off, uint32_t value) {
    base[off / 4u] = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

uint32_t measureTePeriodUs(volatile uint32_t *intf) {
    const uint64_t began = mach_absolute_time();
    uint64_t lastWrap = 0;
    uint32_t best = 0;
    unsigned wraps = 0;
    uint32_t prev = mmioRd(intf, nuwa_panel::kTearLineCount) & 0xffffu;
    for (;;) {
        const uint32_t line = mmioRd(intf, nuwa_panel::kTearLineCount) & 0xffffu;
        const uint64_t now = mach_absolute_time();
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(now - began, &ns);
        if (ns > 100000000ull || wraps >= 4u) break;
        if (prev > 16u && line < prev / 2u) {
            if (lastWrap) {
                uint64_t gap = 0;
                absolutetime_to_nanoseconds(now - lastWrap, &gap);
                const uint32_t us = uint32_t(gap / 1000ull);
                if (us > 1000u && (!best || us < best)) { best = us; ++wraps; }
            }
            lastWrap = now;
        }
        prev = line;
        IODelay(10);
    }
    return best;
}

int sendPacket(volatile uint32_t *dsi, const uint32_t *words, unsigned count) {
    // Matches proven iOS 16 package/power/NuwaBacklight.cpp dsiSendWords():
    // checks command DMA / TPG busy, clears kDsiDmaSchedule (0x390) bit 1 instead of
    // mutating kDsiTrigCtrl (0x84), pads odd word count, restores all saved regs.
    if (!dsi || !words || count == 0u || count > 8u) return -7;
    if ((mmioRd(dsi, nuwa_panel::kDsiCtrl) & 5u) != 5u) return -1;
    if (mmioRd(dsi, nuwa_panel::kDsiStatus) & 2u) return -2;
    if (mmioRd(dsi, nuwa_panel::kDsiTpgCtrl)) return -3;
    if (mmioRd(dsi, nuwa_panel::kDsiIntCtrl) & nuwa_panel::kDsiIntError) return -4;

    const uint64_t began = mach_absolute_time();
    const uint32_t savedDma = mmioRd(dsi, nuwa_panel::kDsiDmaCtrl);
    const uint32_t savedSchedule = mmioRd(dsi, nuwa_panel::kDsiDmaSchedule);
    const uint32_t savedLen = mmioRd(dsi, nuwa_panel::kDsiDmaLength);

    /* Clear all W1C status bits AND keep all DSI0 IRQ enable bits 0 (XNU uses TPG polling only).
     * Never restore savedInt, which would re-enable UEFI-left DSI0 bits on shared level-triggered SPI 115. */
    mmioWr(dsi, nuwa_panel::kDsiIntCtrl, nuwa_panel::kDsiIntStatusBits);
    mmioWr(dsi, nuwa_panel::kDsiTpgCtrl, 0x30006u);
    for (unsigned i = 0; i < count; ++i) {
        mmioWr(dsi, nuwa_panel::kDsiTpgInit, words[i]);
    }
    if (count & 1u) {
        mmioWr(dsi, nuwa_panel::kDsiTpgInit, 0u);
    }
    mmioWr(dsi, nuwa_panel::kDsiDmaCtrl, (savedDma & 0x2bffffffu) | 0x10000000u);
    mmioWr(dsi, nuwa_panel::kDsiDmaSchedule, savedSchedule & ~2u);
    mmioWr(dsi, nuwa_panel::kDsiDmaLength, count * 4u);
    mmioWr(dsi, nuwa_panel::kDsiSwTrigger, 1u);

    int rc = -6;
    uint32_t status = 0;
    for (unsigned n = 0; n < 200u; ++n) {
        status = mmioRd(dsi, nuwa_panel::kDsiIntCtrl);
        if (status & nuwa_panel::kDsiIntError) { rc = -5; break; }
        if (status & nuwa_panel::kDsiIntDmaDone) { rc = 0; break; }
        if (n < 20u) IODelay(10);
        else IOSleep(1);
    }

    mmioWr(dsi, nuwa_panel::kDsiIntCtrl, nuwa_panel::kDsiIntStatusBits);
    mmioWr(dsi, nuwa_panel::kDsiTpgCtrl, 0u);
    mmioWr(dsi, nuwa_panel::kDsiTpgFifoReset, 1u);
    mmioWr(dsi, nuwa_panel::kDsiTpgFifoReset, 0u);
    mmioWr(dsi, nuwa_panel::kDsiDmaCtrl, savedDma);
    mmioWr(dsi, nuwa_panel::kDsiDmaSchedule, savedSchedule);
    mmioWr(dsi, nuwa_panel::kDsiDmaLength, savedLen);

    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);
    const uint32_t us = uint32_t(ns / 1000ull);
    if (us > nuwa_panel_stats[10]) nuwa_panel_stats[10] = us;
    nuwa_panel_stats[8] = nuwa_panel_stats[8] + 1u;
    if (rc != 0) nuwa_panel_stats[9] = nuwa_panel_stats[9] + 1u;
    return rc;
}

int sendSequence(volatile uint32_t *dsi, const nuwa_panel::DcsCmd *cmds, size_t count) {
    uint32_t words[8] = {};
    for (size_t i = 0; i < count; ++i) {
        const unsigned wc = nuwa_panel::packDcsWords(cmds[i], words, sizeof(words) / sizeof(words[0]));
        if (!wc) return -7;
        int rc = -7;
        for (unsigned attempt = 0; attempt < 10u; ++attempt) {
            rc = sendPacket(dsi, words, wc);
            if (rc != -2 && rc != -3) break;
            IOSleep(2);
        }
        if (rc != 0) return rc;
    }
    return 0;
}

IOMemoryMap *mapMmio(uint64_t addr, uint32_t bytes) {
    IODeviceMemory *mem = IODeviceMemory::withRange(addr, bytes);
    IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    return map;
}

IOLock *gDsiLock = nullptr;
IOMemoryMap *gDsiMap = nullptr;
volatile uint32_t *gDsi = nullptr;
IOMemoryMap *gIntfMap = nullptr;
volatile uint32_t *gIntf = nullptr;
IOMemoryMap *gDispCcMap = nullptr;
volatile uint32_t *gDispCc = nullptr;
IOMemoryMap *gDsiPhyMap = nullptr;
volatile uint32_t *gDsiPhy = nullptr;
IOMemoryMap *gVigMap = nullptr;
volatile uint32_t *gVig = nullptr;
bool gSavedVigValid = false;
uint32_t gSavedVig[2][6] = {};
uint32_t gLastLevel = 0xffffffffu;
int gEm16State = -1;
bool gPeakHigh = true;
uint64_t gLastSwitchAbs = 0;

IOLock *ensureLock() {
    IOLock *lock = __atomic_load_n(&gDsiLock, __ATOMIC_ACQUIRE);
    if (!lock) {
        IOLock *fresh = IOLockAlloc();
        if (!fresh) return nullptr;
        IOLock *expected = nullptr;
        if (!__atomic_compare_exchange_n(&gDsiLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            IOLockFree(fresh);
            lock = expected;
        } else {
            lock = fresh;
        }
    }
    return lock;
}

int ensureDsi() {
    IOLock *lock = ensureLock();
    if (!lock) return -1;
    IOLockLock(lock);
    if (!gDsi) {
        IOMemoryMap *map = mapMmio(nuwa_panel::kDsi0Base, nuwa_panel::kDsi0Bytes);
        if (map) {
            gDsiMap = map;
            volatile uint32_t *mapped = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
            /* Quiesce any UEFI-left DSI0 IRQ enable/status bits on shared level-triggered SPI 115. */
            mmioWr(mapped, nuwa_panel::kDsiIntCtrl, nuwa_panel::kDsiIntStatusBits);
            __atomic_store_n(&gDsi, mapped, __ATOMIC_RELEASE);
        }
    }
    volatile uint32_t *dsi = gDsi;
    int rc = dsi ? ((mmioRd(dsi, nuwa_panel::kDsiCtrl) & nuwa_panel::kDsiCtrlEnable) ? 0 : -2) : -1;
    IOLockUnlock(lock);
    return rc;
}

volatile uint32_t *ensureIntf() {
    volatile uint32_t *intf = __atomic_load_n(&gIntf, __ATOMIC_ACQUIRE);
    if (intf) return intf;
    IOLock *lock = ensureLock();
    if (!lock) return nullptr;
    IOLockLock(lock);
    if (!gIntf) {
        IOMemoryMap *map = mapMmio(nuwa_panel::kIntf1Base, nuwa_panel::kIntf1Bytes);
        if (map) {
            gIntfMap = map;
            __atomic_store_n(&gIntf, reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress()), __ATOMIC_RELEASE);
        }
    }
    intf = gIntf;
    IOLockUnlock(lock);
    return intf;
}

volatile uint32_t *ensureDispCc() {
    volatile uint32_t *cc = __atomic_load_n(&gDispCc, __ATOMIC_ACQUIRE);
    if (cc) return cc;
    IOLock *lock = ensureLock();
    if (!lock) return nullptr;
    IOLockLock(lock);
    if (!gDispCc) {
        IOMemoryMap *map = mapMmio(nuwa_panel::kDispCcBase, nuwa_panel::kDispCcBytes);
        if (map) {
            gDispCcMap = map;
            __atomic_store_n(&gDispCc, reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress()), __ATOMIC_RELEASE);
        }
    }
    cc = gDispCc;
    IOLockUnlock(lock);
    return cc;
}

uint32_t calcPllKhz(uint32_t lReg, uint32_t alphaReg) {
    const uint64_t l = lReg & 0xffffu;
    const uint64_t a = alphaReg & 0xffffu;
    return static_cast<uint32_t>((19200ull * ((l << 16) + a)) >> 16);
}

volatile uint32_t *ensureDsiPhy() {
    volatile uint32_t *p = __atomic_load_n(&gDsiPhy, __ATOMIC_ACQUIRE);
    if (p) return p;
    IOLock *lock = ensureLock();
    if (!lock) return nullptr;
    IOLockLock(lock);
    if (!gDsiPhy) {
        IOMemoryMap *map = mapMmio(nuwa_panel::kDsi0PhyBase, nuwa_panel::kDsi0PhyBytes);
        if (map) {
            gDsiPhyMap = map;
            __atomic_store_n(&gDsiPhy, reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress()), __ATOMIC_RELEASE);
        }
    }
    p = gDsiPhy;
    IOLockUnlock(lock);
    return p;
}

volatile uint32_t *ensureVig() {
    volatile uint32_t *v = __atomic_load_n(&gVig, __ATOMIC_ACQUIRE);
    if (v) return v;
    IOLock *lock = ensureLock();
    if (!lock) return nullptr;
    IOLockLock(lock);
    if (!gVig) {
        IOMemoryMap *map = mapMmio(nuwa_panel::kMdpVigBase, nuwa_panel::kMdpVigBytes);
        if (map) {
            gVigMap = map;
            volatile uint32_t *va = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress());
            if (!gSavedVigValid) {
                for (unsigned k = 0; k < 2u; ++k) {
                    const uint32_t base = k * 0x2000u;
                    gSavedVig[k][0] = mmioRd(va, base + nuwa_panel::kVigDangerLut);
                    gSavedVig[k][1] = mmioRd(va, base + nuwa_panel::kVigSafeLut);
                    gSavedVig[k][2] = mmioRd(va, base + nuwa_panel::kVigQosCtrl);
                    gSavedVig[k][3] = mmioRd(va, base + nuwa_panel::kVigCreqLut0);
                    gSavedVig[k][4] = mmioRd(va, base + nuwa_panel::kVigCreqLut1);
                    gSavedVig[k][5] = mmioRd(va, base + nuwa_panel::kVigCdpCntl);
                }
                gSavedVigValid = true;
            }
            __atomic_store_n(&gVig, va, __ATOMIC_RELEASE);
        }
    }
    v = gVig;
    IOLockUnlock(lock);
    return v;
}

}  // namespace

extern "C" int nuwa_panel_open(void) {
    const int err = ensureDsi();
    if (err != 0) return err;
    IOLockLock(gDsiLock);
    const int rc = sendSequence(gDsi, &nuwa_panel::kWrctrldOn, 1) == 0 ? 0 : -3;
    IOLockUnlock(gDsiLock);
    return rc;
}

static volatile bool gPanelSleeping = false;
static volatile bool gPanelOff = false;
static uint32_t gSavedAutorefresh = 0u;
static uint64_t gPanelSleptAbs = 0ull;
static volatile uint32_t gPanelSleepInCnt = 0u;
static volatile uint32_t gPanelSleepOutCnt = 0u;
static volatile int32_t gPanelSleepErr = 0;
static volatile uint32_t gPanelArDiv = 1u;
static volatile uint32_t gPanelArHwPaused = 0u;
static uint64_t gPwrLtpoNs[4] = {};
static uint64_t gPwrLtpoLastNs = 0ULL;
static inline unsigned ltpoDivIdx(uint32_t div) {
    if (div == 2u) return 1u;
    if (div == 4u) return 2u;
    if (div == 12u) return 3u;
    return 0u;
}
static inline void ltpoAccum(uint64_t nowNs, uint32_t div) {
    if (gPwrLtpoLastNs && nowNs > gPwrLtpoLastNs) {
        __atomic_fetch_add(&gPwrLtpoNs[ltpoDivIdx(div)], nowNs - gPwrLtpoLastNs, __ATOMIC_RELAXED);
    }
    gPwrLtpoLastNs = nowNs;
}
static IOSimpleLock *volatile gArLock = nullptr;
static int gDropEn = 0;
static int gAllow10 = 0;
static inline IOSimpleLock *getArLock() {
    IOSimpleLock *lk = __atomic_load_n(&gArLock, __ATOMIC_ACQUIRE);
    if (lk) return lk;
    IOSimpleLock *nlk = IOSimpleLockAlloc();
    if (!nlk) return nullptr;
    IOSimpleLock *expected = nullptr;
    if (__atomic_compare_exchange_n(&gArLock, &expected, nlk, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return nlk;
    }
    IOSimpleLockFree(nlk);
    return expected;
}
static struct nuwa_ltpo_state gLtpoState = {0, 0, 0, 0, 1u, 0u, 0u};
static int gSysctlPanelHz = 121;
SYSCTL_INT(_hw, OID_AUTO, unixnu_panel_hz, CTLFLAG_RD, &gSysctlPanelHz, 0, "nuwa panel refresh Hz");

extern "C" bool nuwa_panel_is_sleeping(void) {
    return __atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&gPanelOff, __ATOMIC_ACQUIRE);
}

static inline void panelArWriteLocked(uint32_t div) {
    if (__atomic_load_n(&gPanelArHwPaused, __ATOMIC_ACQUIRE) || nuwa_panel_is_sleeping()) return;
    if (div != 1u && div != 2u && div != 4u && div != 12u) div = 1u;
    const uint32_t oldDiv = __atomic_load_n(&gPanelArDiv, __ATOMIC_RELAXED);
    if (oldDiv == div) return;
    volatile uint32_t *intf = __atomic_load_n(&gIntf, __ATOMIC_ACQUIRE);
    if (!intf) return;
    const uint32_t cur = mmioRd(intf, nuwa_panel::kTearAutorefresh);
    if (!(cur & (1u << 31))) return; /* only modulate when autorefresh is already enabled */
    const uint32_t next = (cur & ~0xffffu) | div;
    mmioWr(intf, nuwa_panel::kTearAutorefresh, next);
    uint64_t nowNs = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    ltpoAccum(nowNs, oldDiv);
    __atomic_store_n(&gPanelArDiv, div, __ATOMIC_RELEASE);
}

extern "C" void nuwa_panel_ltpo_snapshot(uint64_t divNs[4], uint32_t *curDiv, uint32_t *dbv) {
    uint64_t nowNs = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    const uint32_t d = __atomic_load_n(&gPanelArDiv, __ATOMIC_RELAXED);
    if (IOSimpleLock *arLk = __atomic_load_n(&gArLock, __ATOMIC_ACQUIRE)) {
        IOSimpleLockLock(arLk);
        ltpoAccum(nowNs, d);
        if (divNs) for (unsigned i = 0; i < 4; ++i) divNs[i] = gPwrLtpoNs[i];
        IOSimpleLockUnlock(arLk);
    } else {
        if (divNs) for (unsigned i = 0; i < 4; ++i) divNs[i] = gPwrLtpoNs[i];
    }
    if (curDiv) *curDiv = d;
    if (dbv) *dbv = nuwa_panel_stats[26];
}

static inline uint64_t panelNowNs(void) {
    uint64_t ns = 0ull;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

extern "C" void nuwa_panel_sleep_stats(uint32_t *sleeping, uint32_t *inCnt, uint32_t *outCnt, int32_t *errOut) {
    if (sleeping) *sleeping = nuwa_panel_is_sleeping() ? 1u : 0u;
    if (inCnt) *inCnt = __atomic_load_n(&gPanelSleepInCnt, __ATOMIC_RELAXED);
    if (outCnt) *outCnt = __atomic_load_n(&gPanelSleepOutCnt, __ATOMIC_RELAXED);
    if (errOut) *errOut = __atomic_load_n(&gPanelSleepErr, __ATOMIC_RELAXED);
}

/* Fast (< 1 us) INTF_TEAR_AUTOREFRESH_CONFIG divider helper for 120 -> 60 -> 30 Hz static idle drop. */
extern "C" void nuwa_panel_set_ar_div(uint32_t div) {
    if (nuwa_panel_is_sleeping() || __atomic_load_n(&gPanelArHwPaused, __ATOMIC_ACQUIRE)) return;
    IOSimpleLock *arLk = __atomic_load_n(&gArLock, __ATOMIC_ACQUIRE);
    if (!__atomic_load_n(&gDropEn, __ATOMIC_ACQUIRE) || !arLk) return;
    const uint32_t dbv = nuwa_panel_stats[26];
    const uint64_t nowNs = panelNowNs();
    IOSimpleLockLock(arLk);
    gLtpoState.hw_paused = __atomic_load_n(&gPanelArHwPaused, __ATOMIC_RELAXED);
    uint32_t want = nuwa_ltpo_clamp_div(div, static_cast<uint32_t>(__atomic_load_n(&gAllow10, __ATOMIC_RELAXED)));
    if (want == NUWA_LTPO_DIV_10HZ && !nuwa_ltpo_auto_bd23_allowed(dbv, 0u)) {
        want = NUWA_LTPO_DIV_30HZ;
    }
    if (want == NUWA_LTPO_DIV_120HZ) {
        (void)nuwa_ltpo_note_touch(&gLtpoState, nowNs);
    } else {
        gLtpoState.cur_div = want;
    }
    panelArWriteLocked(want);
    IOSimpleLockUnlock(arLk);
}

extern "C" void nuwa_panel_note_flip(void) {
    IOSimpleLock *arLk = __atomic_load_n(&gArLock, __ATOMIC_ACQUIRE);
    if (nuwa_panel_is_sleeping() || __atomic_load_n(&gPanelArHwPaused, __ATOMIC_ACQUIRE) || !arLk) return;
    const uint64_t nowNs = panelNowNs();
    IOSimpleLockLock(arLk);
    const uint32_t want = nuwa_ltpo_note_flip(&gLtpoState, nowNs);
    panelArWriteLocked(want);
    IOSimpleLockUnlock(arLk);
}

extern "C" void nuwa_panel_touch_wake(void) {
    if (nuwa_panel_is_sleeping() || __atomic_load_n(&gPanelArHwPaused, __ATOMIC_ACQUIRE)) return;
    if (IOSimpleLock *arLk = __atomic_load_n(&gArLock, __ATOMIC_ACQUIRE)) {
        const uint64_t nowNs = panelNowNs();
        IOSimpleLockLock(arLk);
        const uint32_t want = nuwa_ltpo_note_touch(&gLtpoState, nowNs);
        panelArWriteLocked(want);
        IOSimpleLockUnlock(arLk);
    } else if (__atomic_load_n(&gPanelArDiv, __ATOMIC_RELAXED) != 1u) {
        nuwa_panel_set_ar_div(1u);
    }
}

/* Samsung E6 command-mode Display OFF/Sleep IN (keep rails alive, avoid 339-cmd reinit).
 * Follows OEM DTBO qcom,mdss-dsi-off-command: 0x28 -> 20ms -> 0x10 -> 100/120ms settle,
 * stops INTF_TEAR_AUTOREFRESH while asleep, and replays 120Hz + VSYNC_COUNT on wake. */
extern "C" int nuwa_panel_sleep(bool sleep) {
    unsigned en = 1u;
    PE_parse_boot_argn("nuwa-panel-sleep", &en, sizeof en);
    if (!en) return 0;
    const int err = ensureDsi();
    if (err != 0) {
        __atomic_store_n(&gPanelSleepErr, err, __ATOMIC_RELAXED);
        return err;
    }
    IOLockLock(gDsiLock);
    __atomic_store_n(&gPanelArHwPaused, 1u, __ATOMIC_RELEASE);
    volatile uint32_t *dsi = gDsi;
    volatile uint32_t *intf = __atomic_load_n(&gIntf, __ATOMIC_ACQUIRE);
    int rc = 0;
    if (sleep) {
        if (!gPanelSleeping) {
            for (unsigned n = 0; n < 40u && (mmioRd(dsi, nuwa_panel::kDsiStatus) & 6u); ++n) {
                IOSleep(1);
            }
            if (intf) {
                const uint32_t ar = mmioRd(intf, nuwa_panel::kTearAutorefresh);
                if (ar & (1u << 31)) {
                    gSavedAutorefresh = ar;
                    mmioWr(intf, nuwa_panel::kTearAutorefresh, ar & ~(1u << 31));
                    for (unsigned n = 0; n < 10u && (mmioRd(dsi, nuwa_panel::kDsiStatus) & 4u); ++n) {
                        IOSleep(1);
                    }
                }
            }
            static const nuwa_panel::DcsCmd cmdOff = {0x05u, 1u, {0x28u}};
            static const nuwa_panel::DcsCmd cmdSlpIn = {0x05u, 1u, {0x10u}};
            if (!gPanelOff) {
                rc = sendSequence(dsi, &cmdOff, 1u);
                if (rc == 0) {
                    __atomic_store_n(&gPanelOff, true, __ATOMIC_RELEASE);
                    IOSleep(20);
                }
            }
            if (rc == 0) {
                rc = sendSequence(dsi, &cmdSlpIn, 1u);
                if (rc == 0) {
                    gPanelSleptAbs = mach_absolute_time();
                    __atomic_store_n(&gPanelSleeping, true, __ATOMIC_RELEASE);
                    gEm16State = -1;
                    gLastLevel = 0u;
                    __atomic_fetch_add(&gPanelSleepInCnt, 1u, __ATOMIC_RELAXED);
                    IOSleep(100);
                }
            }
        }
    } else {
        if (gPanelSleeping || gPanelOff) {
            static const nuwa_panel::DcsCmd cmdSlpOut = {0x05u, 1u, {0x11u}};
            static const nuwa_panel::DcsCmd cmdOn = {0x05u, 1u, {0x29u}};
            if (gPanelSleeping) {
                uint64_t elapsedNs = 0ull;
                if (gPanelSleptAbs != 0ull) {
                    absolutetime_to_nanoseconds(mach_absolute_time() - gPanelSleptAbs, &elapsedNs);
                }
                if (elapsedNs < 120000000ull) {
                    const uint32_t waitMs = static_cast<uint32_t>((120000000ull - elapsedNs + 999999ull) / 1000000ull);
                    IOSleep(waitMs);
                }
                rc = sendSequence(dsi, &cmdSlpOut, 1u);
                if (rc == 0) {
                    IOSleep(120);
                    /* Replay 120Hz DCS sequence because E6 resets DDIC refresh/TE on 0x10->0x11. */
                    const uint32_t mode = nuwa_panel_stats[1];
                    if (mode == 120u || mode == 121u || mode == 122u) {
                        (void)sendSequence(dsi, nuwa_panel::kWindowFull,
                                           sizeof(nuwa_panel::kWindowFull) / sizeof(nuwa_panel::kWindowFull[0]));
                        (void)sendSequence(dsi, nuwa_panel::kFixTe120,
                                           sizeof(nuwa_panel::kFixTe120) / sizeof(nuwa_panel::kFixTe120[0]));
                        if (mode == 120u) {
                            (void)sendSequence(dsi, nuwa_panel::kManual120,
                                               sizeof(nuwa_panel::kManual120) / sizeof(nuwa_panel::kManual120[0]));
                        } else {
                            (void)sendSequence(dsi, nuwa_panel::kAuto120,
                                               sizeof(nuwa_panel::kAuto120) / sizeof(nuwa_panel::kAuto120[0]));
                        }
                        gEm16State = 0;
                        if (intf && nuwa_panel_stats[21] != 0u) {
                            mmioWr(intf, nuwa_panel::kTearSyncCfgVsync, nuwa_panel_stats[21]);
                        }
                    }
                }
            }
            if (rc == 0) {
                /* Force DBV=0 before DISPON (0x29) so the panel never flashes the prior brightness. */
                const nuwa_panel::DcsCmd cmdZero = nuwa_panel::makeBrightnessCmd(0u);
                rc = sendSequence(dsi, &cmdZero, 1u);
                if (rc == 0) {
                    gLastLevel = 0u;
                    nuwa_panel_stats[26] = 0u;
                }
            }
            if (rc == 0) {
                rc = sendSequence(dsi, &cmdOn, 1u);
            }
            if (rc == 0) {
                IOSleep(5);
                __atomic_store_n(&gPanelSleeping, false, __ATOMIC_RELEASE);
                __atomic_store_n(&gPanelOff, false, __ATOMIC_RELEASE);
                __atomic_fetch_add(&gPanelSleepOutCnt, 1u, __ATOMIC_RELAXED);
                if (intf) {
                    const uint32_t restore = gSavedAutorefresh ? gSavedAutorefresh : mmioRd(intf, nuwa_panel::kTearAutorefresh);
                    if (restore & (1u << 31)) {
                        mmioWr(intf, nuwa_panel::kTearAutorefresh, (restore & ~0xffffu) | 1u);
                        __atomic_store_n(&gPanelArDiv, 1u, __ATOMIC_RELEASE);
                    }
                }
            }
        }
    }
    __atomic_store_n(&gPanelSleepErr, rc, __ATOMIC_RELAXED);
    __atomic_store_n(&gPanelArHwPaused, 0u, __ATOMIC_RELEASE);
    IOLockUnlock(gDsiLock);
    return rc;
}

// Sync Samsung E6 1920Hz PWM / 16-pulse gamma state while holding gDsiLock.
// DBV == 0 sends 0x51 00 00 and resets gEm16State = -1 so next wake always re-applies gamma.
// Crossing/starting at <= 325 enables 16-pulse (BD 21 8F, 65 04); >= 332 restores 3-pulse (BD 21 82, 65 01).
static int syncEm16Locked(volatile uint32_t *dsi, uint32_t clamped) {
    const nuwa_panel::DcsCmd cmd = nuwa_panel::makeBrightnessCmd(clamped);
    int rc = 0;
    if (clamped == 0u) {
        if (gLastLevel != 0u) {
            rc = sendSequence(dsi, &cmd, 1) == 0 ? 0 : -3;
            if (rc == 0) {
                gLastLevel = 0u;
                gEm16State = -1;
                nuwa_panel_stats[26] = 0u;
            }
        }
        return rc;
    }
    /* #60 M6: hysteresis matching NuwaEmCycleDebounce.h (enter <= 325, exit >= 336). */
    const int wantEm16 = (gEm16State < 0)
        ? ((clamped <= 328u) ? 1 : 0)
        : (gEm16State ? ((clamped < 336u) ? 1 : 0) : ((clamped <= 325u) ? 1 : 0));
    if (wantEm16 != gEm16State) {
        nuwa_panel::DcsCmd emCmds[12];
        nuwa_panel::buildEm16PulseCmds(wantEm16 == 1, clamped, emCmds);
        rc = sendSequence(dsi, emCmds, 12) == 0 ? 0 : -3;
        if (rc == 0) {
            gEm16State = wantEm16;
            gLastLevel = clamped;
            nuwa_panel_stats[26] = clamped;
        }
    } else if (clamped != gLastLevel) {
        rc = sendSequence(dsi, &cmd, 1) == 0 ? 0 : -3;
        if (rc == 0) {
            gLastLevel = clamped;
            nuwa_panel_stats[26] = clamped;
        }
    }
    return rc;
}

extern "C" int nuwa_panel_level(uint32_t level) {
    const int err = ensureDsi();
    if (err != 0) return err;
    const uint32_t clamped = nuwa_panel::sanitizePanelDbv(level);
    const uint32_t mode = nuwa_panel_stats[1];
    volatile uint32_t *intf = (mode == 122u) ? ensureIntf() : nullptr;
    IOLockLock(gDsiLock);
    int rc = syncEm16Locked(gDsi, clamped);
    if (rc == 0 && mode == 122u) {
        const bool wantHigh = nuwa_panel::wantsPeakRefreshHyst(clamped, gPeakHigh);
        nuwa_panel_stats[27] = nuwa_panel::kPeakRefreshDbvThreshold;
        if (wantHigh != gPeakHigh) {
            const uint64_t nowAbs = mach_absolute_time();
            uint64_t elapsedNs = 0;
            if (gLastSwitchAbs != 0) absolutetime_to_nanoseconds(nowAbs - gLastSwitchAbs, &elapsedNs);
            const uint64_t cooldownNs = uint64_t(nuwa_panel::kRefreshSwitchCooldownMs) * 1000000ull;
            if (gLastSwitchAbs == 0 || elapsedNs >= cooldownNs) {
                int swRc = 0;
                if (wantHigh) {
                    swRc = sendSequence(gDsi, nuwa_panel::kWindowFull,
                                        sizeof(nuwa_panel::kWindowFull) / sizeof(nuwa_panel::kWindowFull[0]));
                    if (swRc == 0) {
                        swRc = sendSequence(gDsi, nuwa_panel::kFixTe120,
                                            sizeof(nuwa_panel::kFixTe120) / sizeof(nuwa_panel::kFixTe120[0]));
                    }
                    if (swRc == 0) {
                        swRc = sendSequence(gDsi, nuwa_panel::kAuto120,
                                            sizeof(nuwa_panel::kAuto120) / sizeof(nuwa_panel::kAuto120[0]));
                    }
                } else {
                    swRc = sendSequence(gDsi, nuwa_panel::kManual60,
                                        sizeof(nuwa_panel::kManual60) / sizeof(nuwa_panel::kManual60[0]));
                }
                if (swRc == 0) {
                    gPeakHigh = wantHigh;
                    gLastSwitchAbs = nowAbs;
                    nuwa_panel_stats[24] = wantHigh ? 120u : 60u;
                    nuwa_panel_stats[25] = nuwa_panel_stats[25] + 1u;
                    if (intf && nuwa_panel_stats[2] == 1u) {
                        const uint32_t base = nuwa_panel_stats[15];
                        const uint32_t updated = wantHigh ? nuwa_panel::halveVsyncCount(base) : base;
                        if (updated && mmioRd(intf, nuwa_panel::kTearSyncCfgVsync) != updated) {
                            mmioWr(intf, nuwa_panel::kTearSyncCfgVsync, updated);
                            nuwa_panel_stats[21] = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
                        }
                    }
                }
            }
        }
    }
    IOLockUnlock(gDsiLock);
    return rc;
}

static void mdpBoostThread(void *, wait_result_t);

extern "C" void sheng_dpu_probe(void) {
    (void)getArLock();
    unsigned dropV = 0u, ltpoM = 0u;
    PE_parse_boot_argn("nuwa-dpu-idle-drop", &dropV, sizeof dropV);
    PE_parse_boot_argn("nuwa-panel-ltpo-min", &ltpoM, sizeof ltpoM);
    __atomic_store_n(&gAllow10, (ltpoM == 10u) ? 1 : 0, __ATOMIC_RELEASE);
    nuwa_ltpo_init(&gLtpoState, (ltpoM == 10u) ? 1u : 0u);
    __atomic_store_n(&gDropEn, dropV ? 1 : 0, __ATOMIC_RELEASE);
    unsigned mode = 0;
    PE_parse_boot_argn("nuwa-panel-hz", &mode, sizeof(mode));
    if (mode == 0u) return;

    unsigned teSync = 0;
    PE_parse_boot_argn("nuwa-te-sync", &teSync, sizeof(teSync));
    if (mode == 122u) {
        unsigned vsync = 0;
        if (!PE_parse_boot_argn("vsync", &vsync, sizeof(vsync)) || vsync < 120u) {
            /* 120Hz LTPO mode needs the display driver's 120Hz refresh timer (ios27 override uses vsync=60). */
            mode = 1u;
        }
    }
    nuwa_panel_stats[1] = mode;
    nuwa_panel_stats[2] = teSync;
    nuwa_panel_stats[27] = nuwa_panel::kPeakRefreshDbvThreshold;

    const int dsiErr = ensureDsi();
    volatile uint32_t *dsi = (dsiErr == 0 || dsiErr == -2) ? __atomic_load_n(&gDsi, __ATOMIC_ACQUIRE) : nullptr;
    volatile uint32_t *intf = ensureIntf();
    if (!dsi || !intf) {
        nuwa_panel_stats[0] = uint32_t(int32_t(-1));
        IOLog("nuwa-panel: mmio map failed (dsi=%p intf=%p)\n", dsi, intf);
        return;
    }

    nuwa_panel_stats[3] = mmioRd(dsi, nuwa_panel::kDsiHwVersion);
    nuwa_panel_stats[4] = mmioRd(dsi, nuwa_panel::kDsiCtrl);
    nuwa_panel_stats[5] = mmioRd(dsi, nuwa_panel::kDsiDmaCtrl);
    nuwa_panel_stats[6] = mmioRd(dsi, nuwa_panel::kDsiTrigCtrl);
    nuwa_panel_stats[7] = mmioRd(dsi, nuwa_panel::kDsiIntCtrl);

    nuwa_panel_stats[13] = mmioRd(intf, nuwa_panel::kTearVsyncSel);
    nuwa_panel_stats[14] = mmioRd(intf, nuwa_panel::kTearCheckEn);
    nuwa_panel_stats[15] = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
    nuwa_panel_stats[16] = mmioRd(intf, nuwa_panel::kTearSyncCfgHeight);
    nuwa_panel_stats[17] = mmioRd(intf, nuwa_panel::kTearSyncThresh);
    nuwa_panel_stats[18] = mmioRd(intf, nuwa_panel::kTearStartPos);
    nuwa_panel_stats[19] = mmioRd(intf, nuwa_panel::kTearLineCount);
    nuwa_panel_stats[20] = mmioRd(intf, nuwa_panel::kTearAutorefresh);
    nuwa_panel_stats[21] = nuwa_panel_stats[15];
    nuwa_panel_stats[22] = mmioRd(intf, nuwa_panel::kTearIntCountVal);

    if (!(nuwa_panel_stats[4] & nuwa_panel::kDsiCtrlEnable)) {
        nuwa_panel_stats[0] = uint32_t(int32_t(-2));
        IOLog("nuwa-panel: DSI0 disabled (ctrl=%#x)\n", nuwa_panel_stats[4]);
        return;
    }

    nuwa_panel_stats[11] = measureTePeriodUs(intf);

    if (mode == 1u) {
        nuwa_panel_stats[0] = 1u;
        IOLog("nuwa-panel: survey hw=%#x ctrl=%#x dma=%#x trig=%#x te_en=%#x vsync=%#x auto=%#x period=%uus\n",
              nuwa_panel_stats[3], nuwa_panel_stats[4], nuwa_panel_stats[5], nuwa_panel_stats[6],
              nuwa_panel_stats[14], nuwa_panel_stats[15], nuwa_panel_stats[20], nuwa_panel_stats[11]);
        return;
    }

    if (mode == 120u || mode == 121u || mode == 122u) {
        IOLockLock(gDsiLock);
        int rc = sendSequence(dsi, nuwa_panel::kWindowFull,
                              sizeof(nuwa_panel::kWindowFull) / sizeof(nuwa_panel::kWindowFull[0]));
        if (rc == 0) {
            rc = sendSequence(dsi, nuwa_panel::kFixTe120,
                              sizeof(nuwa_panel::kFixTe120) / sizeof(nuwa_panel::kFixTe120[0]));
        }
        if (rc == 0) {
            if (mode == 121u || mode == 122u) {
                rc = sendSequence(dsi, nuwa_panel::kAuto120,
                                  sizeof(nuwa_panel::kAuto120) / sizeof(nuwa_panel::kAuto120[0]));
            } else {
                rc = sendSequence(dsi, nuwa_panel::kManual120,
                                  sizeof(nuwa_panel::kManual120) / sizeof(nuwa_panel::kManual120[0]));
            }
        }
        if (rc == 0) {
            gPeakHigh = true;
            gLastSwitchAbs = 0;
            // kManual120 / kAuto120 resets BD 21 to 3-pulse (0x82); sync software cache and re-apply 16-pulse if low DBV.
            gEm16State = 0;
            if (gLastLevel != 0xffffffffu && gLastLevel > 0u && gLastLevel <= 325u) {
                (void)syncEm16Locked(dsi, gLastLevel);
            }
        }
        IOLockUnlock(gDsiLock);
        if (rc != 0) {
            nuwa_panel_stats[0] = uint32_t(int32_t(-3));
            IOLog("nuwa-panel: DCS switch mode=%u failed (sent=%u tmo=%u)\n",
                  mode, nuwa_panel_stats[8], nuwa_panel_stats[9]);
            return;
        }
        uint32_t stage = 2u;
        if (teSync == 1u) {
            const uint32_t updated = nuwa_panel::halveVsyncCount(nuwa_panel_stats[15]);
            if (updated != nuwa_panel_stats[15]) {
                mmioWr(intf, nuwa_panel::kTearSyncCfgVsync, updated);
                nuwa_panel_stats[21] = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
                stage = 3u;
            }
        }
        IOSleep(50);
        nuwa_panel_stats[12] = measureTePeriodUs(intf);
        nuwa_panel_stats[23] = mmioRd(intf, nuwa_panel::kTearIntCountVal);
        nuwa_panel_stats[24] = 120u;
        nuwa_panel_stats[0] = stage;
        IOLog("nuwa-panel: mode=%u st=%u sent=%u te_before=%uus te_after=%uus vsync=%#x->%#x\n",
              mode, stage, nuwa_panel_stats[8], nuwa_panel_stats[11], nuwa_panel_stats[12],
              nuwa_panel_stats[15], nuwa_panel_stats[21]);
        thread_t t = nullptr;
        if (kernel_thread_start(mdpBoostThread, nullptr, &t) == KERN_SUCCESS && t) {
            thread_deallocate(t);
        }
    } else {
        nuwa_panel_stats[0] = 1u;
    }
}

extern "C" void nuwa_panel_get_stats(uint32_t *mode, uint32_t *peakHz, uint32_t *switches,
                                     uint32_t *teBeforeUs, uint32_t *teAfterUs,
                                     uint32_t *vsyncBase, uint32_t *vsyncCur,
                                     uint32_t *lastDbv, int32_t *lastRc) {
    if (mode)       *mode       = nuwa_panel_stats[1];
    if (peakHz)     *peakHz     = nuwa_panel_stats[24];
    if (switches)   *switches   = nuwa_panel_stats[25];
    if (teBeforeUs) *teBeforeUs = nuwa_panel_stats[11];
    if (teAfterUs)  *teAfterUs  = nuwa_panel_stats[12];
    if (vsyncBase)  *vsyncBase  = nuwa_panel_stats[15];
    if (vsyncCur)   *vsyncCur   = nuwa_panel_stats[21];
    if (lastDbv)    *lastDbv    = nuwa_panel_stats[26];
    if (lastRc)     *lastRc     = (int32_t)nuwa_panel_stats[0];
}

extern "C" uint32_t nuwa_panel_measure_te_us(void) {
    volatile uint32_t *intf = ensureIntf();
    if (!intf) return 0u;
    return measureTePeriodUs(intf);
}

extern "C" uint32_t nuwa_panel_read_vsync_reg(void) {
    volatile uint32_t *intf = ensureIntf();
    if (!intf) return 0u;
    return mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
}

static uint32_t measureWrapPeriodUs(volatile uint32_t *intf, uint32_t reg, uint32_t mask, uint32_t stopAt, uint32_t *outActiveUs) {
    const uint64_t began = mach_absolute_time();
    uint64_t lastWrap = 0;
    uint64_t activeStart = 0;
    uint32_t bestPeriod = 0;
    uint32_t bestActive = 0;
    uint32_t prev = mmioRd(intf, reg) & mask;
    for (;;) {
        const uint32_t val = mmioRd(intf, reg) & mask;
        const uint64_t now = mach_absolute_time();
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(now - began, &ns);
        if (ns > 100000000ull) break;
        if (outActiveUs) {
            if (prev == 0u && val > 0u && val < stopAt) activeStart = now;
            const bool finished = stopAt ? (prev < stopAt && val >= stopAt) : (prev > 16u && val == 0u);
            if (finished && activeStart != 0u) {
                uint64_t act = 0;
                absolutetime_to_nanoseconds(now - activeStart, &act);
                const uint32_t actUs = uint32_t(act / 1000ull);
                if (actUs > 100u && (!bestActive || actUs < bestActive)) bestActive = actUs;
                activeStart = 0u;
            }
        }
        if (prev > 16u && (val + 64u) < prev) {
            if (lastWrap) {
                uint64_t gap = 0;
                absolutetime_to_nanoseconds(now - lastWrap, &gap);
                const uint32_t us = uint32_t(gap / 1000ull);
                if (us > 1000u && (!bestPeriod || us < bestPeriod)) bestPeriod = us;
            }
            lastWrap = now;
        }
        prev = val;
        IODelay(10);
    }
    if (outActiveUs) *outActiveUs = bestActive;
    return bestPeriod;
}

static uint32_t measureDsiBusyUs(volatile uint32_t *dsi) {
    if (!dsi) return 0u;
    const uint64_t began = mach_absolute_time();
    uint64_t rise = 0;
    uint32_t best = 0;
    bool prev = (mmioRd(dsi, nuwa_panel::kDsiStatus) & 4u) != 0u;
    for (;;) {
        const bool cur = (mmioRd(dsi, nuwa_panel::kDsiStatus) & 4u) != 0u;
        const uint64_t now = mach_absolute_time();
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(now - began, &ns);
        if (ns > 100000000ull) break;
        if (!prev && cur) rise = now;
        if (prev && !cur && rise != 0u) {
            uint64_t dur = 0;
            absolutetime_to_nanoseconds(now - rise, &dur);
            const uint32_t us = uint32_t(dur / 1000ull);
            if (us > 100u && (!best || us < best)) best = us;
            rise = 0u;
        }
        prev = cur;
        IODelay(10);
    }
    return best;
}

extern "C" void nuwa_panel_measure_timing(uint32_t *wrPerUs, uint32_t *wrActUs, uint32_t *rdPerUs, uint32_t *vInit) {
    volatile uint32_t *intf = ensureIntf();
    if (!intf) return;
    const uint32_t vi = mmioRd(intf, nuwa_panel::kTearVsyncInitVal) & 0xffffu;
    if (vInit) *vInit = vi;
    uint32_t act = 0u;
    const uint32_t wrP = measureWrapPeriodUs(intf, nuwa_panel::kTearLineCount, 0xffffu, vi ? vi : 3200u, &act);
    const uint32_t rdP = measureWrapPeriodUs(intf, nuwa_panel::kTearIntCountVal, 0xffffu, 0u, nullptr);
    if (wrPerUs) *wrPerUs = wrP;
    if (wrActUs) *wrActUs = act;
    if (rdPerUs) *rdPerUs = rdP;
}

extern "C" uint32_t nuwa_panel_measure_dsi_busy_us(void) {
    return measureDsiBusyUs(__atomic_load_n(&gDsi, __ATOMIC_ACQUIRE));
}

extern "C" void nuwa_panel_get_regs(uint32_t dsiRegs[7], uint32_t teRegs[9]) {
    volatile uint32_t *dsi = __atomic_load_n(&gDsi, __ATOMIC_ACQUIRE);
    if (dsiRegs) {
        dsiRegs[0] = dsi ? mmioRd(dsi, nuwa_panel::kDsiCtrl) : 0u;
        dsiRegs[1] = dsi ? mmioRd(dsi, nuwa_panel::kDsiStatus) : 0u;
        dsiRegs[2] = dsi ? mmioRd(dsi, nuwa_panel::kDsiDmaCtrl) : 0u;
        dsiRegs[3] = dsi ? mmioRd(dsi, nuwa_panel::kDsiTrigCtrl) : 0u;
        dsiRegs[4] = dsi ? mmioRd(dsi, nuwa_panel::kDsiIntCtrl) : 0u;
        dsiRegs[5] = dsi ? mmioRd(dsi, nuwa_panel::kDsiTpgCtrl) : 0u;
        dsiRegs[6] = dsi ? mmioRd(dsi, nuwa_panel::kDsiDmaSchedule) : 0u;
    }
    volatile uint32_t *intf = ensureIntf();
    if (teRegs) {
        teRegs[0] = intf ? mmioRd(intf, nuwa_panel::kTearVsyncSel) : 0u;
        teRegs[1] = intf ? mmioRd(intf, nuwa_panel::kTearCheckEn) : 0u;
        teRegs[2] = intf ? mmioRd(intf, nuwa_panel::kTearSyncCfgVsync) : 0u;
        teRegs[3] = intf ? mmioRd(intf, nuwa_panel::kTearSyncCfgHeight) : 0u;
        teRegs[4] = intf ? mmioRd(intf, nuwa_panel::kTearSyncThresh) : 0u;
        teRegs[5] = intf ? mmioRd(intf, nuwa_panel::kTearStartPos) : 0u;
        teRegs[6] = intf ? mmioRd(intf, nuwa_panel::kTearIntCountVal) : 0u;
        teRegs[7] = intf ? mmioRd(intf, nuwa_panel::kTearLineCount) : 0u;
        teRegs[8] = intf ? mmioRd(intf, nuwa_panel::kTearAutorefresh) : 0u;
    }
}

extern "C" int nuwa_panel_set_mode(uint32_t newMode) {
    if (newMode != 60u && newMode != 120u && newMode != 121u && newMode != 122u) return -22;
    const int dsiErr = ensureDsi();
    if (dsiErr != 0) return dsiErr;
    volatile uint32_t *intf = ensureIntf();
    if (!intf) return -1;

    IOLockLock(gDsiLock);
    const uint32_t base = nuwa_panel_stats[15] ? nuwa_panel_stats[15] : mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
    const bool wantHigh = (newMode == 120u || newMode == 121u) ? true
                        : (newMode == 60u) ? false
                        : nuwa_panel::wantsPeakRefreshHyst(gLastLevel == 0xffffffffu ? nuwa_panel::kPanelDefaultLevel : gLastLevel, gPeakHigh);
    int rc = 0;
    if (wantHigh) {
        rc = sendSequence(gDsi, nuwa_panel::kWindowFull,
                          sizeof(nuwa_panel::kWindowFull) / sizeof(nuwa_panel::kWindowFull[0]));
        if (rc == 0) {
            rc = sendSequence(gDsi, nuwa_panel::kFixTe120,
                              sizeof(nuwa_panel::kFixTe120) / sizeof(nuwa_panel::kFixTe120[0]));
        }
        if (rc == 0) {
            const nuwa_panel::DcsCmd *seq = (newMode == 120u) ? nuwa_panel::kManual120 : nuwa_panel::kAuto120;
            const size_t cnt = (newMode == 120u) ? sizeof(nuwa_panel::kManual120) / sizeof(nuwa_panel::kManual120[0])
                                                 : sizeof(nuwa_panel::kAuto120) / sizeof(nuwa_panel::kAuto120[0]);
            rc = sendSequence(gDsi, seq, cnt);
        }
    } else {
        rc = sendSequence(gDsi, nuwa_panel::kManual60,
                          sizeof(nuwa_panel::kManual60) / sizeof(nuwa_panel::kManual60[0]));
    }
    if (rc == 0) {
        nuwa_panel_stats[1] = newMode;
        nuwa_panel_stats[24] = wantHigh ? 120u : 60u;
        nuwa_panel_stats[25] = nuwa_panel_stats[25] + 1u;
        gPeakHigh = wantHigh;
        gLastSwitchAbs = mach_absolute_time();
        // Refresh-rate DCS sequence resets BD 21 back to 3-pulse; resync software state and re-apply 16-pulse if low DBV.
        gEm16State = 0;
        if (gLastLevel != 0xffffffffu && gLastLevel > 0u && gLastLevel <= 325u) {
            (void)syncEm16Locked(gDsi, gLastLevel);
        }
        if (nuwa_panel_stats[2] == 1u && base) {
            const uint32_t updated = wantHigh ? nuwa_panel::halveVsyncCount(base) : base;
            if (updated && mmioRd(intf, nuwa_panel::kTearSyncCfgVsync) != updated) {
                mmioWr(intf, nuwa_panel::kTearSyncCfgVsync, updated);
            }
            nuwa_panel_stats[21] = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
        }
    }
    IOLockUnlock(gDsiLock);
    return rc;
}

extern "C" void nuwa_panel_get_dispcc(uint32_t out[12]) {
    if (!out) return;
    for (int i = 0; i < 12; ++i) out[i] = 0u;
    volatile uint32_t *cc = ensureDispCc();
    if (!cc) return;
    out[0] = mmioRd(cc, nuwa_panel::kDispCcMdpCmdRcgr);
    out[1] = mmioRd(cc, nuwa_panel::kDispCcMdpCfgRcgr);
    out[2] = mmioRd(cc, nuwa_panel::kDispCcMdpCbcr);
    out[3] = mmioRd(cc, nuwa_panel::kDispCcMdpLutCbcr);
    out[4] = mmioRd(cc, nuwa_panel::kDispCcMdp1Cbcr);
    out[5] = mmioRd(cc, nuwa_panel::kDispCcPll0 + nuwa_panel::kPllMode);
    out[6] = mmioRd(cc, nuwa_panel::kDispCcPll0 + nuwa_panel::kPllOpmode);
    out[7] = mmioRd(cc, nuwa_panel::kDispCcPll0 + nuwa_panel::kPllLVal);
    out[8] = mmioRd(cc, nuwa_panel::kDispCcPll0 + nuwa_panel::kPllAlphaVal);
    out[9] = mmioRd(cc, nuwa_panel::kDispCcPll1 + nuwa_panel::kPllMode);
    out[10] = mmioRd(cc, nuwa_panel::kDispCcPll1 + nuwa_panel::kPllLVal);
    out[11] = mmioRd(cc, nuwa_panel::kDispCcPll1 + nuwa_panel::kPllAlphaVal);
}

extern "C" int nuwa_panel_set_vsync_count(uint32_t count) {
    if (count < 30u || count > 200u) return -22;
    volatile uint32_t *intf = ensureIntf();
    if (!intf) return -1;
    IOLockLock(gDsiLock);
    const uint32_t old = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
    const uint32_t next = (old & ~nuwa_panel::kVsyncCountMask) | (count & nuwa_panel::kVsyncCountMask);
    mmioWr(intf, nuwa_panel::kTearSyncCfgVsync, next);
    nuwa_panel_stats[21] = mmioRd(intf, nuwa_panel::kTearSyncCfgVsync);
    IOLockUnlock(gDsiLock);
    return 0;
}

extern "C" int nuwa_panel_set_mdp_cfg(uint32_t srcSel, uint32_t hidDiv, uint32_t *outEstKhz) {
    if (outEstKhz) *outEstKhz = 0u;
    if ((srcSel != 1u && srcSel != 4u) || hidDiv < 3u || hidDiv > 15u) return -22;
    volatile uint32_t *cc = ensureDispCc();
    if (!cc) return -1;
    IOLockLock(gDsiLock);
    const uint32_t pllBase = (srcSel == 4u) ? nuwa_panel::kDispCcPll1 : nuwa_panel::kDispCcPll0;
    const uint32_t pllMode = mmioRd(cc, pllBase + nuwa_panel::kPllMode);
    if ((pllMode & (1u << 31)) == 0u || (pllMode & 1u) == 0u) {
        IOLockUnlock(gDsiLock);
        return -19; // PLL not locked / output disabled
    }
    const uint32_t pllKhz = calcPllKhz(mmioRd(cc, pllBase + nuwa_panel::kPllLVal),
                                       mmioRd(cc, pllBase + nuwa_panel::kPllAlphaVal));
    const uint32_t estKhz = static_cast<uint32_t>((uint64_t(pllKhz) * 2ull) / uint64_t(hidDiv + 1u));
    if (outEstKhz) *outEstKhz = estKhz;
    if (estKhz < 100000u || estKhz > 400000u) {
        IOLockUnlock(gDsiLock);
        return -34; // refuse outside 100..400 MHz
    }
    const bool mmcxNom = (&native_video_stats[0] != nullptr && native_video_stats[0] >= 6 &&
                          (native_video_stats[14] & 1) != 0);
    if (estKhz > 330000u && !mmcxNom) {
        IOLockUnlock(gDsiLock);
        return -13; // refuse > 330 MHz (SVS ceiling) until MMCX is voted Nominal
    }
    const uint32_t cmd0 = mmioRd(cc, nuwa_panel::kDispCcMdpCmdRcgr);
    if (cmd0 & 1u) {
        IOLockUnlock(gDsiLock);
        return -16; // RCG update already busy
    }
    const uint32_t oldCfg = mmioRd(cc, nuwa_panel::kDispCcMdpCfgRcgr);
    const uint32_t newCfg = (oldCfg & ~0x7ffu) | ((srcSel & 7u) << 8) | (hidDiv & 0x1fu);
    mmioWr(cc, nuwa_panel::kDispCcMdpCfgRcgr, newCfg);
    mmioWr(cc, nuwa_panel::kDispCcMdpCmdRcgr, cmd0 | 1u);
    int rc = -60;
    for (unsigned i = 0; i < 1000u; ++i) {
        if ((mmioRd(cc, nuwa_panel::kDispCcMdpCmdRcgr) & 1u) == 0u) { rc = 0; break; }
        IODelay(1);
    }
    IOLockUnlock(gDsiLock);
    return rc;
}

extern "C" void nuwa_panel_get_phy_vig(uint32_t phy[12], uint32_t vig[12]) {
    if (phy) {
        for (int i = 0; i < 12; ++i) phy[i] = 0u;
        volatile uint32_t *cc = ensureDispCc();
        if (cc) {
            phy[0] = mmioRd(cc, nuwa_panel::kDispCcPclk0CmdRcgr);
            phy[1] = mmioRd(cc, nuwa_panel::kDispCcPclk0CfgRcgr);
            phy[2] = mmioRd(cc, nuwa_panel::kDispCcByte0CmdRcgr);
            phy[3] = mmioRd(cc, nuwa_panel::kDispCcByte0CfgRcgr);
            phy[4] = mmioRd(cc, nuwa_panel::kDispCcByte0DivReg);
        }
        volatile uint32_t *dp = ensureDsiPhy();
        if (dp) {
            phy[5] = mmioRd(dp, nuwa_panel::kDsiPhyClkCfg0);
            phy[6] = mmioRd(dp, nuwa_panel::kDsiPhyClkCfg1);
            phy[7] = mmioRd(dp, nuwa_panel::kDsiPllOff + nuwa_panel::kDsiPllDecDiv);
            phy[8] = mmioRd(dp, nuwa_panel::kDsiPllOff + nuwa_panel::kDsiPllFracLo);
            phy[9] = mmioRd(dp, nuwa_panel::kDsiPllOff + nuwa_panel::kDsiPllFracMid);
            phy[10] = mmioRd(dp, nuwa_panel::kDsiPllOff + nuwa_panel::kDsiPllFracHi);
            phy[11] = mmioRd(dp, nuwa_panel::kDsiPllOff + nuwa_panel::kDsiPllOutdiv);
        }
    }
    if (vig) {
        for (int i = 0; i < 12; ++i) vig[i] = 0u;
        volatile uint32_t *va = ensureVig();
        if (va) {
            for (unsigned k = 0; k < 2u; ++k) {
                const uint32_t base = k * 0x2000u;
                vig[k * 6u + 0u] = mmioRd(va, base + nuwa_panel::kVigDangerLut);
                vig[k * 6u + 1u] = mmioRd(va, base + nuwa_panel::kVigSafeLut);
                vig[k * 6u + 2u] = mmioRd(va, base + nuwa_panel::kVigQosCtrl);
                vig[k * 6u + 3u] = mmioRd(va, base + nuwa_panel::kVigCreqLut0);
                vig[k * 6u + 4u] = mmioRd(va, base + nuwa_panel::kVigCreqLut1);
                vig[k * 6u + 5u] = mmioRd(va, base + nuwa_panel::kVigCdpCntl);
            }
        }
    }
}

extern "C" int nuwa_panel_set_vig_qos(uint32_t mode) {
    if (mode > 2u) return -22;
    volatile uint32_t *va = ensureVig();
    if (!va) return -1;
    IOLockLock(gDsiLock);
    for (unsigned k = 0; k < 2u; ++k) {
        const uint32_t base = k * 0x2000u;
        if (mode == 0u && gSavedVigValid) {
            mmioWr(va, base + nuwa_panel::kVigDangerLut, gSavedVig[k][0]);
            mmioWr(va, base + nuwa_panel::kVigSafeLut, gSavedVig[k][1]);
            mmioWr(va, base + nuwa_panel::kVigQosCtrl, gSavedVig[k][2]);
            mmioWr(va, base + nuwa_panel::kVigCreqLut0, gSavedVig[k][3]);
            mmioWr(va, base + nuwa_panel::kVigCreqLut1, gSavedVig[k][4]);
            mmioWr(va, base + nuwa_panel::kVigCdpCntl, gSavedVig[k][5]);
        } else if (mode == 1u) {
            mmioWr(va, base + nuwa_panel::kVigCdpCntl, 0x9u);
        } else if (mode == 2u) {
            mmioWr(va, base + nuwa_panel::kVigDangerLut, 0x0000ffffu);
            mmioWr(va, base + nuwa_panel::kVigSafeLut, 0x0000ff00u);
            mmioWr(va, base + nuwa_panel::kVigQosCtrl, gSavedVig[k][2] | 1u);
            mmioWr(va, base + nuwa_panel::kVigCreqLut0, 0x66666666u);
            mmioWr(va, base + nuwa_panel::kVigCreqLut1, 0x00112233u);
            mmioWr(va, base + nuwa_panel::kVigCdpCntl, gSavedVig[k][5] | 0x9u);
        }
    }
    IOLockUnlock(gDsiLock);
    return 0;
}

static void mdpBoostThread(void *, wait_result_t) {
    // Wait for VideoProbe to vote MMCX to NOMINAL (native_video_stats[0] >= 6, [14] bit 0)
    // before raising MDP_CLK from 325 MHz (SVS ceiling) to 390 MHz (hdiv 5 -> 4 on 975 MHz PLL0).
    // Apply SM8550 QSEED3Lite CREQ_LUT + preserve CDP immediately (no voltage change needed).
    (void)nuwa_panel_set_vig_qos(2u);
    bool boosted = false;
    for (unsigned i = 0; i < 600u; ++i) {
        const bool mmcxNom = (&native_video_stats[0] != nullptr &&
                              native_video_stats[0] >= 6 &&
                              (native_video_stats[14] & 1) != 0);
        if (mmcxNom) {
            uint32_t cc[12] = {};
            nuwa_panel_get_dispcc(cc);
            const uint32_t src = (cc[1] >> 8) & 7u;
            const uint32_t hdiv = cc[1] & 0x1fu;
            uint32_t estKhz = 0u;
            int rc = 0;
            if (src == 1u && hdiv == 5u) {
                rc = nuwa_panel_set_mdp_cfg(1u, 4u, &estKhz);
            }
            if (rc == 0) {
                /* MDP_CLK raised 325->390 MHz (x6/5): rescale saved VSYNC_COUNT before 120Hz reprogram. */
                if (src == 1u && hdiv == 5u && nuwa_panel_stats[15] != 0u) {
                    const uint32_t orig = nuwa_panel_stats[15];
                    const uint32_t cnt = orig & 0x7ffffu;
                    const uint32_t scaled = ((cnt * 6u + 2u) / 5u) & 0x7ffffu;
                    nuwa_panel_stats[15] = (orig & ~0x7ffffu) | scaled;
                }
                const uint32_t wantMode = (nuwa_panel_stats[1] == 121u || nuwa_panel_stats[1] == 122u)
                    ? nuwa_panel_stats[1] : 120u;
                (void)nuwa_panel_set_mode(wantMode);
                IOSleep(50);
                volatile uint32_t *intf = ensureIntf();
                if (intf) nuwa_panel_stats[12] = measureTePeriodUs(intf);
                IOLog("nuwa-panel: mdp-boost ok mdp=%uMHz te=%uus\n",
                      estKhz / 1000u, nuwa_panel_stats[12]);
            } else {
                IOLog("nuwa-panel: mdp-boost skipped/err rc=%d est=%uMHz src=%u hdiv=%u\n",
                      rc, estKhz / 1000u, src, hdiv);
            }
            boosted = true;
            break;
        }
        IOSleep(200);
    }
    if (!boosted) {
        IOLog("nuwa-panel: mdp-boost timeout waiting for MMCX nominal\n");
    }
    thread_terminate(current_thread());
}

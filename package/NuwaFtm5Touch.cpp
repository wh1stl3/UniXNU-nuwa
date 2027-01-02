// SPDX-License-Identifier: BSD-2-Clause-Patent
// STMicroelectronics FTM5 (st,fts / SALIXP) SPI4 touch driver for Xiaomi 13 Pro (nuwa, SM8550).
// Uses RPMh (ldob12 1.8V + ldom6 3.2V) and narrow TLMM Mode-0 bit-bang SPI on GPIO 44..47 / 24..25
// (matching hardware-verified B-track nuwa_input.c) and publishes to NativeHidInput via seqlock + sink.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOReturn.h>
#include <libkern/libkern.h>
#include <stdint.h>
#include <string.h>
#include "BootTime.h"
#include "NuwaFtm5Core.h"
#include "NuwaFtm5HwSpiPolicy.h"
#include "NuwaCpuFreqPolicy.h"
#include "nuwa-touch/NuwaEdgeFilter.h"
#include "NuwaTapToWakeCore.h"
#include "AppsSmmuLock.h"
extern "C" {
#include "GeniSpi.h"
#include "TouchBoard.h"
#include "SmmuBypass.h"
}

extern "C" {
volatile uint32_t native_touch_stage_req, native_touch_stage_done, native_touch_step, native_touch_frames,
    native_touch_valid, native_touch_contacts, native_touch_hid_reports;
volatile int native_touch_error;
volatile int native_touch_last_x = -1, native_touch_last_y = -1;
volatile uint32_t native_touch_seq, native_touch_count;
volatile int native_touch_xs[12], native_touch_ys[12], native_touch_ids[12];
volatile uint8_t native_touch_majors[12], native_touch_minors[12], native_touch_palms[12];
volatile int32_t native_touch_strokes[16][7];
volatile uint32_t native_touch_stroke_count;
volatile int32_t native_touch_extent[4] = {0x7fffffff, -1, 0x7fffffff, -1};
volatile uint32_t native_touch_cost[9];
volatile uint32_t native_touch_irq_stats[4];
volatile uint32_t nuwa_touch_irq_ext[8];
volatile uint32_t native_touch_ttw[4];
volatile uint32_t nuwa_touch_diag[4];
char nuwa_fts_row[120] = "FTS idle";
volatile uint32_t nuwa_hid_rpt_ok = 0u;
volatile uint32_t nuwa_hid_rpt_err = 0u;
volatile uint32_t nuwa_hid_rpt_offline = 0u;
volatile int32_t nuwa_hid_rpt_last_err = 0;
volatile uint32_t nuwa_hid_stage = 0u;
volatile uint32_t nuwa_touch_tap_seq = 0u;
volatile uint32_t nuwa_touch_scroll_seq = 0u;
volatile uint32_t nuwa_touch_scroll_heavy = 0u;
volatile uint32_t nuwa_touch_scroll_active = 0u;
volatile uint32_t nuwa_touch_heavy_enter_seq = 0u;
volatile uint64_t nuwa_touch_heavy_enter_ns = 0ULL;
}
static struct nuwa_touch_gesture_tracker gGestureTracker = {};

extern "C" void nuwa_panel_touch_wake(void) __attribute__((weak_import));
extern "C" void nuwa_trace_event_export(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) __attribute__((weak_import));
extern "C" int armcpu_spi_share(uint32_t, void (*)(void *), void *) __attribute__((weak_import));
extern "C" void nuwa_cpufreq_display_power(bool on) __attribute__((weak_import));
extern "C" void nuwa_backlight_prewake(void) __attribute__((weak_import));
extern "C" void nuwa_gpu_display_power(bool on) __attribute__((weak_import));
extern "C" void nuwa_thermal_display_power(bool on) __attribute__((weak_import));
extern "C" void nuwa_bb_display_power(bool on) __attribute__((weak_import));
extern "C" void nuwa_cpufreq_wake(void) __attribute__((weak_import));
extern "C" void nuwa_gpu_dcvs_wake(void) __attribute__((weak_import));
extern "C" bool sheng_buttons_press(uint32_t mask, uint32_t ms) __attribute__((weak_import));
static void (*volatile gTouchSink)(void *);
static void *volatile gTouchSinkContext;
static IOLock *gTouchPublishLock = nullptr;
static volatile bool gTouchDisplayOn = true;
static volatile uint32_t gTouchForceRecover = 0u;
static volatile uint32_t gTouchWork = 0u;
static volatile uint32_t gTtwMode = 2u;
static nuwa_ttw_state_t gTtw;
static IOSimpleLock *gTtwLock = nullptr;
static volatile uint32_t *volatile gTouchIrqRegs = nullptr;

constexpr uint32_t kTlmmSummaryIntid = 32u + 208u;
constexpr uint32_t kTouchIrqCfgMasked = (3u << 5) | (1u << 4); /* APSS=3, level=0, active-low=0, RAW=1, EN=0 */
constexpr uint32_t kTouchIrqCfgArmed = kTouchIrqCfgMasked | 1u;
enum : uint32_t {
    kWorkIrq = 1u << 0,
    kWorkDisp = 1u << 1,
    kWorkRecover = 1u << 2,
    kWorkTtw = 1u << 3,
};

static inline void queueTouchWork(uint32_t bits) {
    const uint32_t prev = __atomic_fetch_or(&gTouchWork, bits, __ATOMIC_RELEASE);
    if (prev == 0u) {
        thread_wakeup((event_t)&gTouchWork);
    }
}

static inline void disableTouchIrqPin(void) {
    volatile uint32_t *r = __atomic_load_n(&gTouchIrqRegs, __ATOMIC_ACQUIRE);
    if (!r) return;
    r[2] = kTouchIrqCfgMasked;
    r[3] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline void armTouchIrqPin(void) {
    volatile uint32_t *r = __atomic_load_n(&gTouchIrqRegs, __ATOMIC_ACQUIRE);
    if (!r) return;
    r[3] = 0u;
    r[2] = kTouchIrqCfgArmed;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void touchIrq(void *) {
    volatile uint32_t *r = __atomic_load_n(&gTouchIrqRegs, __ATOMIC_ACQUIRE);
    if (!r) return;
    const uint32_t cfg = r[2];
    const uint32_t sts = r[3];
    if (!(cfg & 1u)) return;
    if (!(sts & 1u)) {
        __atomic_fetch_add(&nuwa_touch_irq_ext[1], 1u, __ATOMIC_RELAXED);
        return;
    }
    r[2] = kTouchIrqCfgMasked;
    r[3] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
    __atomic_fetch_add(&nuwa_touch_irq_ext[0], 1u, __ATOMIC_RELAXED);
    queueTouchWork(kWorkIrq);
}

static inline uint64_t touchNowNs(void) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

extern "C" uint32_t nuwa_touch_disp_on(void) {
    return __atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE) ? 1u : 0u;
}

extern "C" uint32_t nuwa_touch_ttw_armed(void) {
    return (!__atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&gTtwMode, __ATOMIC_ACQUIRE) != 0u) ? 1u : 0u;
}

extern "C" void nuwa_touch_set_ttw_mode(uint32_t mode) {
    const uint32_t m = mode > 2u ? 2u : mode;
    __atomic_store_n(&gTtwMode, m, __ATOMIC_RELEASE);
    __atomic_store_n(&nuwa_touch_irq_ext[7], m, __ATOMIC_RELAXED);
    __atomic_store_n(&native_touch_ttw[0], m, __ATOMIC_RELAXED);
    if (gTtwLock) {
        const IOInterruptState st = IOSimpleLockLockDisableInterrupt(gTtwLock);
        gTtw.enabled = m ? 1u : 0u;
        gTtw.required_taps = (m >= 2u) ? 2u : 1u;
        nuwa_ttw_on_controller_reset(&gTtw);
        IOSimpleLockUnlockEnableInterrupt(gTtwLock, st);
    }
    queueTouchWork(kWorkTtw);
}

extern "C" void nuwa_touch_request_recover(void) {
    __atomic_store_n(&gTouchForceRecover, 1u, __ATOMIC_RELEASE);
    queueTouchWork(kWorkRecover);
}

extern "C" void nuwa_touch_display_power(bool on) {
    __atomic_store_n(&gTouchDisplayOn, on, __ATOMIC_RELEASE);
    if (gTtwLock) {
        const uint64_t now = touchNowNs();
        const IOInterruptState st = IOSimpleLockLockDisableInterrupt(gTtwLock);
        nuwa_ttw_on_display_power(&gTtw, on ? 1u : 0u, now, native_touch_contacts);
        IOSimpleLockUnlockEnableInterrupt(gTtwLock, st);
    }
    queueTouchWork(kWorkDisp);
    thread_wakeup((event_t)&gTouchDisplayOn);
}

static IOLock *ensureTouchPublishLock(void) {
    IOLock *l = __atomic_load_n(&gTouchPublishLock, __ATOMIC_ACQUIRE);
    if (l) return l;
    IOLock *fresh = IOLockAlloc();
    if (!fresh) return nullptr;
    IOLock *expected = nullptr;
    if (__atomic_compare_exchange_n(&gTouchPublishLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return fresh;
    }
    IOLockFree(fresh);
    return expected;
}

extern "C" void native_touch_set_sink(void (*sink)(void *), void *context) {
    gTouchSinkContext = context;
    __atomic_store_n(&gTouchSink, sink, __ATOMIC_RELEASE);
    __atomic_store_n(&nuwa_hid_stage, sink ? 5u : 0u, __ATOMIC_RELEASE);
}

namespace {

constexpr uint64_t kCmdDbPa = 0x81c60000ULL;
constexpr uint64_t kCmdDbSize = 0x20000ULL;
constexpr uint32_t kCmdDbMagic = 0x0c0330dbu;
constexpr uint32_t kCmdDbHdr = 144u;
constexpr uint32_t kCmdDbEnt = 24u;

constexpr uint64_t kRscDrv2Pa = 0x17a20000ULL;
constexpr uint64_t kRscSize = 0x10000ULL;
constexpr uint32_t kRscTcsOff = 0x0d00u;
constexpr uint32_t kRscTcsStride = 672u;

// Narrow TLMM mappings covering ONLY GPIO 24..25 and GPIO 44..47 (never touches hypervisor-reserved 32..39).
constexpr uint64_t kTlmmPa = 0x0f100000ULL;
constexpr uint32_t kGpioStride = 0x1000u;
constexpr unsigned kPinRst = 24u;
constexpr unsigned kPinIrq = 25u;
constexpr unsigned kPinMiso = 44u;
constexpr unsigned kPinMosi = 45u;
constexpr unsigned kPinSck = 46u;
constexpr unsigned kPinCs = 47u;

struct MmioRegion {
    IOMemoryMap *map = nullptr;
    uintptr_t va = 0;
};

bool mapRegion(uint64_t phys, uint64_t length, MmioRegion &r) {
    IODeviceMemory *mem = IODeviceMemory::withRange(phys, length);
    r.map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (mem) mem->release();
    r.va = r.map ? static_cast<uintptr_t>(r.map->getVirtualAddress()) : 0;
    return r.va != 0;
}

void unmapRegion(MmioRegion &r) {
    if (r.map) {
        r.map->release();
        r.map = nullptr;
    }
    r.va = 0;
}

inline uint32_t rd32(uintptr_t base, uint32_t off) {
    const uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
    __asm__ volatile("dmb oshld" ::: "memory");
    return v;
}

inline void wr32(uintptr_t base, uint32_t off, uint32_t val) {
    __asm__ volatile("dmb oshst" ::: "memory");
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    __asm__ volatile("dsb osh" ::: "memory");
}

void spinUs(unsigned us) {
    uint64_t freq = 0, start = 0, now = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(start));
    const uint64_t ticks = ((freq ? freq : 19200000ULL) * us) / 1000000ULL + 1ULL;
    do {
        __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(now));
    } while (now - start < ticks);
}

uint16_t cmdDbU16(uintptr_t db, uint32_t off) {
    const uint32_t v = rd32(db, off & ~3u);
    return static_cast<uint16_t>(v >> (8u * (off & 3u)));
}

bool cmdDbLookup(uintptr_t db, const char *name, uint32_t *addrOut) {
    uint32_t key[2] = {0, 0};
    for (unsigned i = 0; i < 8u && name[i]; ++i) {
        key[i / 4u] |= static_cast<uint32_t>(static_cast<uint8_t>(name[i])) << (8u * (i % 4u));
    }
    for (unsigned s = 0; s < 8u; ++s) {
        const uint32_t h = 8u + 16u * s;
        const uint16_t slave = cmdDbU16(db, h);
        if (!slave) break;
        const uint32_t heads = kCmdDbHdr + cmdDbU16(db, h + 2u);
        const uint16_t count = cmdDbU16(db, h + 6u);
        if (heads > kCmdDbSize || static_cast<uint32_t>(count) * kCmdDbEnt > kCmdDbSize - heads) return false;
        for (unsigned e = 0; e < count; ++e) {
            const uint32_t ent = heads + e * kCmdDbEnt;
            if (rd32(db, ent) == key[0] && rd32(db, ent + 4u) == key[1]) {
                const uint32_t addr = rd32(db, ent + 16u);
                if ((addr >> 16) != 4u || (addr & 0xfu) != 0u) return false;
                *addrOut = addr;
                return true;
            }
        }
    }
    return false;
}

void rpmhSend1(uintptr_t tcsBase, unsigned tcs, uint32_t addr, uint32_t val) {
    AppsSmmuLock smmuLock;
    if (!smmuLock.ready()) return;
    const uint32_t b = kRscTcsStride * tcs;
    const uint32_t bit = 1u << tcs;
    wr32(tcsBase, b + 0x24u, 0);
    wr32(tcsBase, 0x08u, bit);
    wr32(tcsBase, b + 0x34u, 0x10108u);
    wr32(tcsBase, b + 0x38u, addr);
    wr32(tcsBase, b + 0x3cu, val);
    wr32(tcsBase, b + 0x20u, 1u);
    wr32(tcsBase, b + 0x2cu, 1u);
    wr32(tcsBase, b + 0x24u, 1u << 16);
    wr32(tcsBase, b + 0x24u, (1u << 16) | (1u << 24));
    IOSleep(3);
    wr32(tcsBase, 0x08u, bit);
    wr32(tcsBase, b + 0x24u, 0);
    wr32(tcsBase, b + 0x2cu, 0);
    wr32(tcsBase, b + 0x20u, 0);
}

bool rpmhEnableRails() {
    MmioRegion db, rsc;
    if (!mapRegion(kCmdDbPa, kCmdDbSize, db) || !mapRegion(kRscDrv2Pa, kRscSize, rsc)) {
        unmapRegion(rsc);
        unmapRegion(db);
        IOLog("NuwaFtm5Touch: RPMh/cmd-db map failed\n");
        return false;
    }
    bool ok = false;
    const uint32_t magic = rd32(db.va, 4u);
    uint32_t ldob12 = 0, ldom6 = 0;
    const uint32_t drvId = rd32(rsc.va, 0u);
    if (magic == kCmdDbMagic && cmdDbLookup(db.va, "ldob12", &ldob12) && cmdDbLookup(db.va, "ldom6", &ldom6) &&
        ((drvId >> 16) & 0xffu) >= 3u && drvId != 0xffffffffu) {
        const uintptr_t tcsBase = rsc.va + kRscTcsOff;
        unsigned chosen = 0;
        for (unsigned t = 0; t < 3u; ++t) {
            const uint32_t b = kRscTcsStride * t;
            const uint32_t st = rd32(tcsBase, b + 0x28u);
            const uint32_t ctl = rd32(tcsBase, b + 0x24u);
            const uint32_t en = rd32(tcsBase, b + 0x2cu);
            if ((st & 1u) && ctl == 0u && en == 0u) {
                chosen = t;
                break;
            }
        }
        // Only the chosen TCS needs its completion latch; never enable the shared TCS 2 IRQ bit.
        const uint32_t irqBit = (chosen == 2u) ? 0u : (1u << chosen);
        wr32(tcsBase, 0x00u, (rd32(tcsBase, 0x00u) & ~0x4u) | irqBit);
        // Enable VDD (ldob12 1.8V) then AVDD (ldom6 3.2V).
        rpmhSend1(tcsBase, chosen, ldob12 + 8u, 7u);
        rpmhSend1(tcsBase, chosen, ldob12 + 0u, 1800u);
        rpmhSend1(tcsBase, chosen, ldob12 + 4u, 1u);
        IOSleep(2);
        rpmhSend1(tcsBase, chosen, ldom6 + 8u, 7u);
        rpmhSend1(tcsBase, chosen, ldom6 + 0u, 3200u);
        rpmhSend1(tcsBase, chosen, ldom6 + 4u, 1u);
        IOSleep(15);
        ok = true;
    } else {
        IOLog("NuwaFtm5Touch: RPMh init skipped magic=%x drv=%x\n", magic, drvId);
    }
    unmapRegion(rsc);
    unmapRegion(db);
    return ok;
}

struct TouchPins {
    MmioRegion touch; // GPIO 24..25
    MmioRegion spi;   // GPIO 44..47
    MmioRegion gccLow, gccS4, gccHalt, gccVote;
    MmioRegion wrapper, se, smmu;
    IOBufferMemoryDescriptor *dmaMem = nullptr;
    addr64_t dmaPhys = 0;
    uint8_t *dmaVirt = nullptr;
    uint64_t dfsLevelHz[TB_DFS_LEVELS] = {};
    uint32_t hwActualHz = 0u;
    int hwMode = NUWA_FTM5_SPI_SW;
    mutable struct geni_spi geni = {};
    mutable struct nuwa_ftm5_hwspi_guard hwGuard = {};
    mutable bool hwActive = false;

    static constexpr size_t kDmaBytes = 4096u;

    static uint32_t geniRd(void *ctx, uint32_t reg) {
        return rd32(reinterpret_cast<uintptr_t>(ctx), reg);
    }
    static void geniWr(void *ctx, uint32_t reg, uint32_t val) {
        wr32(reinterpret_cast<uintptr_t>(ctx), reg, val);
    }
    static void geniDelayUs(void *, unsigned us) {
        spinUs(us);
    }
    static uint32_t smmuRdCb(void *ctx, unsigned off) {
        return rd32(reinterpret_cast<uintptr_t>(ctx), off);
    }
    static void smmuWrCb(void *ctx, unsigned off, uint32_t val) {
        wr32(reinterpret_cast<uintptr_t>(ctx), off, val);
    }
    static void cacheRange(void *virt, size_t len, int op) {
        const uintptr_t start = reinterpret_cast<uintptr_t>(virt) & ~63ULL;
        const uintptr_t end = (reinterpret_cast<uintptr_t>(virt) + len + 63ULL) & ~63ULL;
        __asm__ volatile("dsb sy" ::: "memory");
        for (uintptr_t p = start; p < end; p += 64ULL) {
            if (op == 0) __asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
            else if (op == 1) __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
            else __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    static void dmaClean(void *, void *virt, size_t len) { cacheRange(virt, len, 0); }
    static void dmaCleanInval(void *, void *virt, size_t len) { cacheRange(virt, len, 1); }
    static void dmaInval(void *, void *virt, size_t len) { cacheRange(virt, len, 2); }

    const char *spiModeLabel() const {
        if (hwActive) return (hwMode == NUWA_FTM5_SPI_HW_DMA) ? "hw-dma" : "hw-fifo";
        return hwGuard.fell_back ? "sw-fb" : "sw";
    }

    void releaseHwSpiMaps() {
        if (dmaMem) {
            dmaMem->complete();
            dmaMem->release();
            dmaMem = nullptr;
        }
        dmaPhys = 0;
        dmaVirt = nullptr;
        unmapRegion(smmu);
        unmapRegion(se);
        unmapRegion(wrapper);
        unmapRegion(gccVote);
        unmapRegion(gccHalt);
        unmapRegion(gccS4);
        unmapRegion(gccLow);
    }

    void restoreSwSpi() const {
        hwActive = false;
        hwGuard.active = 0u;
        cfg(kPinCs, 0u, 2u, true, true);
        cfg(kPinSck, 0u, 2u, true, false);
        cfg(kPinMosi, 0u, 2u, true, false);
        cfg(kPinMiso, 0u, 2u, false, false);
    }

    bool prepareHwDma() {
        dmaMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            2u * kDmaBytes, 0xfffffff000ULL);
        if (!dmaMem || dmaMem->prepare() != kIOReturnSuccess) return false;
        addr64_t segLen = 0;
        dmaPhys = dmaMem->getPhysicalSegment(0, &segLen);
        dmaVirt = static_cast<uint8_t *>(dmaMem->getBytesNoCopy());
        if (!dmaVirt || !dmaPhys || segLen < 2u * kDmaBytes) return false;
        memset(dmaVirt, 0, 2u * kDmaBytes);
        cacheRange(dmaVirt, 2u * kDmaBytes, 1);
        if (!mapRegion(TB_APPS_SMMU_BASE, TB_APPS_SMMU_SIZE, smmu)) return false;
        AppsSmmuLock smmuGuard;
        if (!smmuGuard.ready()) return false;
        struct smmu_io io = {reinterpret_cast<void *>(smmu.va), smmuRdCb, smmuWrCb};
        struct smmu_bypass_diag diag = {};
        struct smmu_plan plan = smmu_plan_bypass_scan(&io, TB_QUP_SMMU_SID, dmaPhys, 2u * kDmaBytes, &diag);
        if (plan.error) {
            IOLog("NuwaFtm5Touch: hwspi smmu plan failed: %s\n", plan.error);
            return false;
        }
        const char *err = smmu_configure_bypass(&io, &plan, TB_QUP_SMMU_SID);
        if (err) {
            IOLog("NuwaFtm5Touch: hwspi smmu cfg failed: %s\n", err);
            return false;
        }
        geni.use_dma = 1;
        geni.dma.ctx = this;
        geni.dma.clean = dmaClean;
        geni.dma.clean_inval = dmaCleanInval;
        geni.dma.inval = dmaInval;
        geni.dma.tx_virt = dmaVirt;
        geni.dma.rx_virt = dmaVirt + kDmaBytes;
        geni.dma.tx_phys = dmaPhys;
        geni.dma.rx_phys = dmaPhys + kDmaBytes;
        geni.dma.size = kDmaBytes;
        return true;
    }

    bool initHwSpi(uint32_t reqHz) {
        const uint32_t targetHz = nuwa_ftm5_hwspi_clamp_hz(reqHz);
        if (!mapRegion(TB_GCC_BASE + 0x0000ULL, 0x1000ULL, gccLow) ||
            !mapRegion(TB_GCC_BASE + 0x18000ULL, 0x1000ULL, gccS4) ||
            !mapRegion(TB_GCC_BASE + 0x23000ULL, 0x1000ULL, gccHalt) ||
            !mapRegion(TB_GCC_BASE + 0x52000ULL, 0x1000ULL, gccVote) ||
            !mapRegion(TB_QUP_WRAPPER_BASE, 0x2000ULL, wrapper) ||
            !mapRegion(TB_SE_BASE, TB_SE_SIZE, se)) {
            IOLog("NuwaFtm5Touch: hwspi map failed, falling back to sw\n");
            releaseHwSpiMaps();
            return false;
        }
        /* Vote GPLL0 and QUP1_SE4 clocks and wait for branches to ungate. */
        wr32(gccVote.va, TB_GCC_GPLL0_ENABLE & 0xfffu, rd32(gccVote.va, TB_GCC_GPLL0_ENABLE & 0xfffu) | 1u);
        for (unsigned i = 0; i < 10000u && !(rd32(gccLow.va, TB_GCC_GPLL0_MODE) & (1u << 31)); ++i) spinUs(10);
        wr32(gccVote.va, TB_GCC_VOTE_ENABLE & 0xfffu, rd32(gccVote.va, TB_GCC_VOTE_ENABLE & 0xfffu) | TB_VOTE_ALL);
        auto running = [](uint32_t cbcr) { return !(cbcr & TB_CBCR_CLK_OFF) || (cbcr & 2u); };
        bool clkOk = false;
        for (unsigned i = 0; i < 2000u && !clkOk; ++i) {
            clkOk = running(rd32(gccHalt.va, TB_HALT_M_AHB & 0xfffu)) &&
                    running(rd32(gccHalt.va, TB_HALT_S_AHB & 0xfffu)) &&
                    !(rd32(gccHalt.va, TB_HALT_CORE & 0xfffu) & TB_CBCR_CLK_OFF) &&
                    !(rd32(gccHalt.va, TB_HALT_CORE_2X & 0xfffu) & TB_CBCR_CLK_OFF) &&
                    !(rd32(gccS4.va, TB_HALT_S4 & 0xfffu) & TB_CBCR_CLK_OFF);
            if (!clkOk) spinUs(10);
        }
        if (!clkOk) {
            IOLog("NuwaFtm5Touch: hwspi clock wait failed, falling back to sw\n");
            releaseHwSpiMaps();
            return false;
        }
        for (unsigned l = 0; l < TB_DFS_LEVELS; ++l) {
            const uint32_t c = rd32(gccS4.va, (TB_S4_RCG + TB_RCG_PERF_CFG(l)) & 0xfffu);
            const uint32_t m = rd32(gccS4.va, (TB_S4_RCG + TB_RCG_PERF_M(l)) & 0xfffu);
            const uint32_t n = rd32(gccS4.va, (TB_S4_RCG + TB_RCG_PERF_N(l)) & 0xfffu);
            dfsLevelHz[l] = tb_dfs_level_hz(c, m, n);
        }
        memset(&geni, 0, sizeof(geni));
        geni.se = {reinterpret_cast<void *>(se.va), geniRd, geniWr, geniDelayUs};
        geni.wrapper = {reinterpret_cast<void *>(wrapper.va), geniRd, geniWr, geniDelayUs};
        geni.poll_only = 1;
        geni.poll_limit = 200000u;
        int rc = geni_spi_read_info(&geni);
        if (rc != 0 || geni.info.protocol != GENI_PROTO_SPI) {
            IOLog("NuwaFtm5Touch: hwspi read_info rc=%d proto=%u, falling back to sw\n", rc, geni.info.protocol);
            releaseHwSpiMaps();
            return false;
        }
        int dmaReady = 0;
        if (geni.info.fifo_disabled) {
            dmaReady = prepareHwDma() ? 1 : 0;
        }
        hwMode = nuwa_ftm5_hwspi_select_mode(0, geni.info.fifo_disabled, dmaReady);
        if (hwMode == NUWA_FTM5_SPI_SW) {
            IOLog("NuwaFtm5Touch: hwspi fifo_dis=%u dma=%d, falling back to sw\n",
                  geni.info.fifo_disabled, dmaReady);
            releaseHwSpiMaps();
            return false;
        }
        rc = geni_spi_init(&geni);
        if (rc != 0) {
            IOLog("NuwaFtm5Touch: hwspi init rc=%d, falling back to sw\n", rc);
            releaseHwSpiMaps();
            return false;
        }
        struct tb_clock_choice choice = {};
        if (tb_choose_clock(dfsLevelHz, TB_DFS_LEVELS, geni.oversampling, targetHz, &choice) != 0) {
            IOLog("NuwaFtm5Touch: hwspi choose_clock hz=%u failed, falling back to sw\n", targetHz);
            releaseHwSpiMaps();
            return false;
        }
        rc = geni_spi_set_clock(&geni, targetHz, static_cast<unsigned>(choice.sclk_hz), choice.level);
        if (rc != 0) {
            IOLog("NuwaFtm5Touch: hwspi set_clock rc=%d, falling back to sw\n", rc);
            releaseHwSpiMaps();
            return false;
        }
        rc = geni_spi_setup(&geni, TB_SPI_MODE, 0u);
        if (rc != 0) {
            IOLog("NuwaFtm5Touch: hwspi setup rc=%d, falling back to sw\n", rc);
            releaseHwSpiMaps();
            return false;
        }
        /* Switch GPIO 44..47 to QUP1_SE4 only after GENI SPI setup succeeds. */
        const uint32_t pinCfg = tb_pin_cfg(TB_FUNC_QUP1_SE4, TB_DRIVE_6MA);
        for (unsigned i = 0; i < 4u; ++i) wr32(spi.va, i * kGpioStride, pinCfg);
        hwActualHz = static_cast<uint32_t>(choice.actual_hz);
        hwActive = true;
        nuwa_ftm5_hwspi_guard_init(&hwGuard, 1);
        IOLog("NuwaFtm5Touch: hwspi=%s hz=%u fifo_dis=%u proto=%u\n",
              spiModeLabel(), hwActualHz, geni.info.fifo_disabled, geni.info.protocol);
        return true;
    }

    uint32_t ctlOff(unsigned pin) const {
        if (pin >= kPinMiso) return (pin - kPinMiso) * kGpioStride;
        return (pin - kPinRst) * kGpioStride;
    }
    uintptr_t win(unsigned pin) const { return (pin >= kPinMiso) ? spi.va : touch.va; }

    void cfg(unsigned pin, unsigned pull, unsigned drive, bool out, bool high) const {
        const uintptr_t base = win(pin);
        const uint32_t ctl = ctlOff(pin);
        if (out) {
            const uint32_t io = rd32(base, ctl + 4u);
            wr32(base, ctl + 4u, (io & ~2u) | (high ? 2u : 0u));
        }
        wr32(base, ctl, (pull & 3u) | ((drive & 7u) << 6) | (out ? 0x200u : 0u));
    }

    inline void set(unsigned pin, bool high) const {
        *reinterpret_cast<volatile uint32_t *>(win(pin) + ctlOff(pin) + 4u) = high ? 2u : 0u;
        __asm__ volatile("dsb osh" ::: "memory");
    }

    inline unsigned get(unsigned pin) const {
        const uint32_t v = *reinterpret_cast<volatile uint32_t *>(win(pin) + ctlOff(pin) + 4u);
        __asm__ volatile("dmb oshld" ::: "memory");
        return v & 1u;
    }

    uint8_t spiByte(uint8_t tx) const {
        uint8_t rx = 0;
        for (int bit = 7; bit >= 0; --bit) {
            set(kPinMosi, ((tx >> bit) & 1u) != 0u);
            spinUs(1);
            set(kPinSck, true);
            spinUs(1);
            rx = static_cast<uint8_t>((rx << 1) | get(kPinMiso));
            set(kPinSck, false);
        }
        return rx;
    }

    void swSpiWrite(const uint8_t *tx, unsigned nt) const {
        set(kPinSck, false);
        set(kPinCs, false);
        spinUs(2);
        for (unsigned i = 0; i < nt; ++i) (void)spiByte(tx[i]);
        spinUs(10);
        set(kPinCs, true);
        set(kPinMosi, false);
        spinUs(10);
    }

    void swSpiWriteRead(const uint8_t *tx, unsigned nt, uint8_t *rx, unsigned nr, bool hasDummy, uint8_t *dummyOut) const {
        set(kPinSck, false);
        set(kPinCs, false);
        spinUs(2);
        for (unsigned i = 0; i < nt; ++i) (void)spiByte(tx[i]);
        uint8_t dummy = 0;
        if (hasDummy) dummy = spiByte(0x00u);
        if (dummyOut) *dummyOut = dummy;
        for (unsigned i = 0; i < nr; ++i) rx[i] = spiByte(0x00u);
        spinUs(10);
        set(kPinCs, true);
        set(kPinMosi, false);
        spinUs(10);
    }

    void spiWrite(const uint8_t *tx, unsigned nt) const {
        if (hwActive) {
            size_t total = 0u;
            if (nuwa_ftm5_hwspi_plan_xfer(nt, 0u, 0, &total, nullptr, nullptr) == 0) {
                const int rc = geni_spi_transfer(&geni, tx, nullptr, total, 0);
                if (rc == 0) {
                    (void)nuwa_ftm5_hwspi_guard_record(&hwGuard, 0);
                    return;
                }
                if (nuwa_ftm5_hwspi_guard_record(&hwGuard, rc)) {
                    IOLog("NuwaFtm5Touch: hwspi write err=%d, falling back to sw\n", rc);
                    restoreSwSpi();
                } else {
                    return;
                }
            }
        }
        swSpiWrite(tx, nt);
    }

    void spiWriteRead(const uint8_t *tx, unsigned nt, uint8_t *rx, unsigned nr, bool hasDummy, uint8_t *dummyOut) const {
        if (hwActive) {
            size_t total = 0u;
            if (nuwa_ftm5_hwspi_plan_xfer(nt, nr, hasDummy ? 1 : 0, &total, nullptr, nullptr) == 0) {
                uint8_t txBuf[NUWA_FTM5_HWSPI_MAX_XFER];
                uint8_t rxBuf[NUWA_FTM5_HWSPI_MAX_XFER];
                if (nuwa_ftm5_hwspi_pack_tx(txBuf, sizeof(txBuf), tx, nt, total) == 0) {
                    const int rc = geni_spi_transfer(&geni, txBuf, rxBuf, total, 0);
                    if (rc == 0) {
                        (void)nuwa_ftm5_hwspi_unpack_rx(rxBuf, nt, hasDummy ? 1 : 0, dummyOut, rx, nr);
                        (void)nuwa_ftm5_hwspi_guard_record(&hwGuard, 0);
                        return;
                    }
                    if (nuwa_ftm5_hwspi_guard_record(&hwGuard, rc)) {
                        IOLog("NuwaFtm5Touch: hwspi xfer err=%d, falling back to sw\n", rc);
                        restoreSwSpi();
                    } else {
                        if (dummyOut) *dummyOut = 0u;
                        if (nr) memset(rx, 0, nr);
                        return;
                    }
                }
            }
        }
        swSpiWriteRead(tx, nt, rx, nr, hasDummy, dummyOut);
    }
};

void hwregWrite(const TouchPins &pins, uint32_t addr, uint8_t val) {
    const uint8_t cmd[6] = {
        0xfau, static_cast<uint8_t>(addr >> 24), static_cast<uint8_t>(addr >> 16),
        static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr), val,
    };
    pins.spiWrite(cmd, sizeof(cmd));
}

void hwregRead(const TouchPins &pins, uint32_t addr, uint8_t *rx, unsigned nr, uint8_t *dummyOut) {
    const uint8_t cmd[5] = {
        0xfbu, static_cast<uint8_t>(addr >> 24), static_cast<uint8_t>(addr >> 16),
        static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr),
    };
    pins.spiWriteRead(cmd, sizeof(cmd), rx, nr, true, dummyOut);
}

void spi4ModeSet(const TouchPins &pins) {
    hwregWrite(pins, 0x20000032u, 0x10u);
    hwregWrite(pins, 0x20000034u, 0x02u);
    hwregWrite(pins, 0x2000003eu, 0x07u);
    hwregWrite(pins, 0x2000003du, 0x30u);
    hwregWrite(pins, 0x2000002du, 0x02u);
}

void ftsDrain(const TouchPins &pins, unsigned maxEvents) {
    const uint8_t cmd[1] = {0x87u};
    uint8_t evt[8];
    for (unsigned i = 0; i < maxEvents; ++i) {
        pins.spiWriteRead(cmd, 1, evt, 8, true, nullptr);
        if (evt[0] == 0x00u || evt[0] == 0xffu) break;
    }
}

void ftsStartSensing(const TouchPins &pins, bool thpOff) {
    const uint8_t scanOff[3] = {0xa0u, 0x00u, 0x00u};
    const uint8_t cmdThpOff[3] = {0xc0u, 0x21u, 0x01u};
    const uint8_t scanOn[3] = {0xa0u, 0x00u, 0x01u};
    pins.spiWrite(scanOff, sizeof(scanOff));
    IOSleep(20);
    if (thpOff) {
        pins.spiWrite(cmdThpOff, sizeof(cmdThpOff));
        IOSleep(10);
    }
    hwregWrite(pins, 0x20000029u, 0x02u);
    IOSleep(10);
    pins.spiWrite(scanOn, sizeof(scanOn));
    IOSleep(20);
}

void ftsHardwareReset(const TouchPins &pins) {
    pins.set(kPinRst, false);
    IOSleep(10);
    pins.set(kPinRst, true);
    IOSleep(50);
    const uint8_t fifoCmd[1] = {0x87u};
    uint8_t evt[8] = {};
    for (unsigned i = 0; i < 30u; ++i) {
        pins.spiWriteRead(fifoCmd, 1, evt, 8, true, nullptr);
        if (evt[0] == 0x03u) break;
        IOSleep(10);
    }
}

bool ftsRecoverController(const TouchPins &pins, bool useRpmh, bool thpOff, bool forceRearm, uint32_t *tierOut) {
    uint8_t id[2] = {}, d = 0;
    uint32_t tier = NUWA_FTM5_TIER_REARM;
    hwregRead(pins, 0x20000000u, id, 2, &d);
    nuwa_touch_diag[1] = (static_cast<uint32_t>(id[0]) << 8) | id[1];
    if (!nuwa_ftm5_chip_id_ok(id[0])) {
        tier = NUWA_FTM5_TIER_SPI4;
        spi4ModeSet(pins);
        IOSleep(15);
        hwregRead(pins, 0x20000000u, id, 2, &d);
        nuwa_touch_diag[1] = (static_cast<uint32_t>(id[0]) << 8) | id[1];
    }
    if (!nuwa_ftm5_chip_id_ok(id[0])) {
        tier = NUWA_FTM5_TIER_RESET;
        ftsHardwareReset(pins);
        spi4ModeSet(pins);
        IOSleep(15);
        hwregRead(pins, 0x20000000u, id, 2, &d);
        nuwa_touch_diag[1] = (static_cast<uint32_t>(id[0]) << 8) | id[1];
    }
    if (!nuwa_ftm5_chip_id_ok(id[0]) && useRpmh) {
        tier = NUWA_FTM5_TIER_RPMH_RESET;
        rpmhEnableRails();
        ftsHardwareReset(pins);
        spi4ModeSet(pins);
        IOSleep(15);
        hwregRead(pins, 0x20000000u, id, 2, &d);
        nuwa_touch_diag[1] = (static_cast<uint32_t>(id[0]) << 8) | id[1];
    }
    const bool ok = nuwa_ftm5_chip_id_ok(id[0]);
    if (tierOut) *tierOut = ok ? tier : static_cast<uint32_t>(NUWA_FTM5_TIER_FAILED);
    if (ok && (forceRearm || tier != NUWA_FTM5_TIER_REARM)) {
        ftsDrain(pins, 32u);
        ftsStartSensing(pins, thpOff);
        ftsDrain(pins, 16u);
    }
    if (tier != NUWA_FTM5_TIER_REARM || !ok) {
        IOLog("NuwaFtm5Touch: recover tier=%u id=%02x:%02x ok=%u\n",
              ok ? tier : static_cast<uint32_t>(NUWA_FTM5_TIER_FAILED), id[0], id[1], ok ? 1u : 0u);
    }
    return ok;
}

struct Stroke {
    int id, x0, y0, x1, y1, frames;
    uint32_t t0Ms;
};
Stroke gStrokes[NUWA_FTM5_MAX_SLOTS];
unsigned gStrokeCount;

void trackStrokes(unsigned count, const int *ids, const int *xs, const int *ys) {
    const uint32_t now = static_cast<uint32_t>(boot_mach_ms(mach_absolute_time()));
    for (unsigned i = 0; i < count; ++i) {
        if (xs[i] < native_touch_extent[0]) native_touch_extent[0] = xs[i];
        if (xs[i] > native_touch_extent[1]) native_touch_extent[1] = xs[i];
        if (ys[i] < native_touch_extent[2]) native_touch_extent[2] = ys[i];
        if (ys[i] > native_touch_extent[3]) native_touch_extent[3] = ys[i];
        unsigned k = 0;
        while (k < gStrokeCount && gStrokes[k].id != ids[i]) ++k;
        if (k == gStrokeCount) {
            if (gStrokeCount == NUWA_FTM5_MAX_SLOTS) continue;
            gStrokes[gStrokeCount++] = {ids[i], xs[i], ys[i], xs[i], ys[i], 0, now};
        }
        gStrokes[k].x1 = xs[i];
        gStrokes[k].y1 = ys[i];
        ++gStrokes[k].frames;
    }
    for (unsigned k = 0; k < gStrokeCount;) {
        bool live = false;
        for (unsigned i = 0; i < count && !live; ++i) live = (ids[i] == gStrokes[k].id);
        if (live) {
            ++k;
            continue;
        }
        volatile int32_t *r = native_touch_strokes[native_touch_stroke_count & 15u];
        r[0] = static_cast<int32_t>(gStrokes[k].t0Ms);
        r[1] = static_cast<int32_t>(now - gStrokes[k].t0Ms);
        r[2] = gStrokes[k].x0;
        r[3] = gStrokes[k].y0;
        r[4] = gStrokes[k].x1;
        r[5] = gStrokes[k].y1;
        r[6] = gStrokes[k].frames;
        native_touch_stroke_count = native_touch_stroke_count + 1u;
        gStrokes[k] = gStrokes[--gStrokeCount];
    }
}

static struct {
    uint32_t keepalives;
    uint64_t lastPublishAbs, keepaliveIntervalAbs, lastHwEventAbs, stuckTimeoutAbs;
    uint8_t ditherPhase;
    unsigned lastCount;
    int lastIds[NUWA_FTM5_MAX_SLOTS];
    int lastXs[NUWA_FTM5_MAX_SLOTS];
    int lastYs[NUWA_FTM5_MAX_SLOTS];
    uint8_t lastMajors[NUWA_FTM5_MAX_SLOTS];
    uint8_t lastMinors[NUWA_FTM5_MAX_SLOTS];
    uint8_t lastPalms[NUWA_FTM5_MAX_SLOTS];
} gKeepalive;
static nuwa_edge_filter_state gEdgeFilter;
static unsigned gEdgeFilterEnabled = 1u;
static unsigned gEdgePalmMajor = NUWA_EDGE_KBD_PALM_MAJOR;
static volatile uint32_t gSyntheticTouchActive = 0u;

void publishContacts(unsigned count, const int *ids, const int *xs, const int *ys, bool dither = false,
                     const uint8_t *majors = nullptr, const uint8_t *minors = nullptr, const uint8_t *palms = nullptr) {
    IOLock *lk = ensureTouchPublishLock();
    if (lk) IOLockLock(lk);
    trackStrokes(count, ids, xs, ys);
    native_touch_contacts = count;
    if (count > 0u) {
        native_touch_last_x = xs[0];
        native_touch_last_y = ys[0];
    }
    native_touch_seq = native_touch_seq + 1u;
    __asm__ volatile("dmb ish" ::: "memory");
    native_touch_count = count;
    gKeepalive.lastCount = (count > NUWA_FTM5_MAX_SLOTS) ? NUWA_FTM5_MAX_SLOTS : count;
    for (unsigned i = 0; i < count && i < 12u; ++i) {
        int x = xs[i];
        if (x >= NUWA_FTM5_HID_MAX_X) x = NUWA_FTM5_HID_MAX_X - 1;
        if (dither) x = (x + 1 < NUWA_FTM5_HID_MAX_X) ? (x + 1) : (x - 1);
        const uint8_t maj = majors ? majors[i] : 0u;
        const uint8_t min = minors ? minors[i] : 0u;
        const uint8_t plm = palms ? palms[i] : 0u;
        native_touch_ids[i] = ids[i];
        native_touch_xs[i] = x;
        native_touch_ys[i] = ys[i];
        native_touch_majors[i] = maj;
        native_touch_minors[i] = min;
        native_touch_palms[i] = plm;
        if (i < NUWA_FTM5_MAX_SLOTS) {
            gKeepalive.lastIds[i] = ids[i];
            gKeepalive.lastXs[i] = xs[i];
            gKeepalive.lastYs[i] = ys[i];
            gKeepalive.lastMajors[i] = maj;
            gKeepalive.lastMinors[i] = min;
            gKeepalive.lastPalms[i] = plm;
        }
    }
    __asm__ volatile("dmb ish" ::: "memory");
    native_touch_seq = native_touch_seq + 1u;
    gKeepalive.lastPublishAbs = mach_absolute_time();
    {
        const enum nuwa_touch_boost_mode prevMode = (enum nuwa_touch_boost_mode)gGestureTracker.mode;
        const enum nuwa_touch_boost_mode curMode = nuwa_touch_gesture_step(
            &gGestureTracker, count, count > 0u ? xs[0] : 0, count > 0u ? ys[0] : 0);
        if (curMode == NUWA_TOUCH_TAP && prevMode == NUWA_TOUCH_NONE) {
            __atomic_store_n(&nuwa_touch_scroll_active, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&nuwa_touch_scroll_heavy, 0u, __ATOMIC_RELEASE);
            __atomic_fetch_add(&nuwa_touch_tap_seq, 1u, __ATOMIC_RELEASE);
        } else if (curMode == NUWA_TOUCH_SCROLL_LIGHT || curMode == NUWA_TOUCH_SCROLL_HEAVY) {
            static uint64_t sLastGpuScrollWakeNs = 0ULL;
            const uint32_t isHeavy = (curMode == NUWA_TOUCH_SCROLL_HEAVY) ? 1u : 0u;
            /* #5: publish scroll/heavy state BEFORE releasing scroll_seq so consumers never see stale heavy=0. */
            const uint64_t wkNowNs = touchNowNs();
            __atomic_store_n(&nuwa_touch_scroll_active, 1u, __ATOMIC_RELEASE);
            __atomic_store_n(&nuwa_touch_scroll_heavy, isHeavy, __ATOMIC_RELEASE);
            /* P1-5: independent edge seq + true event timestamp for TAP/LIGHT/NONE -> HEAVY. */
            if (isHeavy && prevMode != NUWA_TOUCH_SCROLL_HEAVY) {
                __atomic_store_n(&nuwa_touch_heavy_enter_ns, wkNowNs, __ATOMIC_RELEASE);
                __atomic_fetch_add(&nuwa_touch_heavy_enter_seq, 1u, __ATOMIC_RELEASE);
            }
            __atomic_fetch_add(&nuwa_touch_scroll_seq, 1u, __ATOMIC_RELEASE);
            const bool wakeGpu = (prevMode != curMode) ||
                                 (isHeavy && (wkNowNs >= sLastGpuScrollWakeNs + 150000000ULL));
            if (wakeGpu && &nuwa_gpu_dcvs_wake) {
                sLastGpuScrollWakeNs = wkNowNs;
                nuwa_gpu_dcvs_wake();
            }
        } else if (curMode == NUWA_TOUCH_NONE) {
            __atomic_store_n(&nuwa_touch_scroll_active, 0u, __ATOMIC_RELEASE);
            __atomic_store_n(&nuwa_touch_scroll_heavy, 0u, __ATOMIC_RELEASE);
        }
    }
    if (lk) IOLockUnlock(lk);
    if (&nuwa_trace_event_export) {
        uint32_t mask = 0u;
        for (unsigned i = 0; i < count && i < 12u; ++i) {
            mask |= (1u << (static_cast<unsigned>(ids[i]) & 31u));
        }
        const uint64_t xy = count > 0u
            ? ((static_cast<uint64_t>(static_cast<uint32_t>(xs[0])) << 16) | (static_cast<uint32_t>(ys[0]) & 0xffffu))
            : 0ull;
        nuwa_trace_event_export(1u, 1u, mask, xy);
    }
    if (void (*sink)(void *) = __atomic_load_n(&gTouchSink, __ATOMIC_ACQUIRE)) {
        sink(gTouchSinkContext);
    }
}

// Replay the last FILTERED snapshot (never raw st) so suppressed palm touches cannot leak during keepalive.
void maybeKeepalive(const nuwa_ftm5_state &st) {
    if (!st.active_mask || !gKeepalive.lastCount || !native_touch_contacts || !gKeepalive.keepaliveIntervalAbs) return;
    if (__atomic_load_n(&gSyntheticTouchActive, __ATOMIC_ACQUIRE)) return;
    if (mach_absolute_time() - gKeepalive.lastPublishAbs < gKeepalive.keepaliveIntervalAbs) return;
    gKeepalive.ditherPhase ^= 1u;
    ++gKeepalive.keepalives;
    publishContacts(gKeepalive.lastCount, gKeepalive.lastIds, gKeepalive.lastXs, gKeepalive.lastYs,
                    gKeepalive.ditherPhase != 0u, gKeepalive.lastMajors, gKeepalive.lastMinors, gKeepalive.lastPalms);
}

static void publishFilteredState(const nuwa_ftm5_state &st, bool &hidDown) {
    int ids[NUWA_FTM5_MAX_SLOTS], xs[NUWA_FTM5_MAX_SLOTS], ys[NUWA_FTM5_MAX_SLOTS];
    int sxs[NUWA_FTM5_MAX_SLOTS], sys[NUWA_FTM5_MAX_SLOTS];
    uint8_t majors[NUWA_FTM5_MAX_SLOTS], minors[NUWA_FTM5_MAX_SLOTS], palms[NUWA_FTM5_MAX_SLOTS];
    const unsigned n = nuwa_ftm5_pack_ext(&st, ids, xs, ys, sxs, sys, majors, minors, palms, NUWA_FTM5_MAX_SLOTS);
    if (!gEdgeFilterEnabled) {
        hidDown = (n > 0u);
        publishContacts(n, ids, xs, ys, false, majors, minors, palms);
        return;
    }
    nuwa_edge_point epts[NUWA_FTM5_MAX_SLOTS];
    for (unsigned i = 0u; i < n; ++i) {
        epts[i].x = sxs[i];
        epts[i].y = sys[i];
        epts[i].id = static_cast<uint8_t>((ids[i] > 0) ? (ids[i] - 1) : 0);
        epts[i].major = majors[i];
        epts[i].minor = minors[i];
        epts[i].palm = palms[i];
    }
    const uint64_t nowMs = touchNowNs() / 1000000ULL;
    const nuwa_edge_multi_decision dec =
        nuwa_edge_filter_step_multi(&gEdgeFilter, hidDown, epts, n, nowMs, static_cast<uint8_t>(gEdgePalmMajor));

    // If an active edge contact morphed into a palm, emit one TouchValid=0 cancel frame first.
    if (dec.palm_cancel_mask != 0u) {
        int cids[NUWA_FTM5_MAX_SLOTS], cxs[NUWA_FTM5_MAX_SLOTS], cys[NUWA_FTM5_MAX_SLOTS];
        uint8_t cmaj[NUWA_FTM5_MAX_SLOTS], cmin[NUWA_FTM5_MAX_SLOTS], cplm[NUWA_FTM5_MAX_SLOTS];
        unsigned cn = 0u;
        for (unsigned i = 0u; i < n; ++i) {
            if (dec.palm_cancel_mask & (1u << i)) {
                cids[cn] = ids[i]; cxs[cn] = xs[i]; cys[cn] = ys[i];
                cmaj[cn] = majors[i]; cmin[cn] = minors[i]; cplm[cn] = 1u;
                ++cn;
            }
        }
        if (cn > 0u) publishContacts(cn, cids, cxs, cys, false, cmaj, cmin, cplm);
    }

    if (dec.active_count > 0u) {
        int oids[NUWA_FTM5_MAX_SLOTS], oxs[NUWA_FTM5_MAX_SLOTS], oys[NUWA_FTM5_MAX_SLOTS];
        uint8_t omaj[NUWA_FTM5_MAX_SLOTS], omin[NUWA_FTM5_MAX_SLOTS], oplm[NUWA_FTM5_MAX_SLOTS];
        // On inward swipe_release, emit one anchor frame at (start_x, start_y) inside the edge band
        // so NativeHidInput edge::mark() latches kIOHIDDigitizerEventFromEdgeTip for edge-back gestures.
        if (dec.anchor_mask != 0u) {
            for (unsigned k = 0u; k < dec.active_count; ++k) {
                const unsigned idx = static_cast<unsigned>(dec.active_indices[k]);
                oids[k] = ids[idx];
                if (dec.anchor_mask & (1u << idx)) {
                    oxs[k] = nuwa_ftm5_scale(static_cast<unsigned>(dec.anchor_x[idx]),
                                             NUWA_FTM5_SUPER_MAX_X, NUWA_FTM5_HID_MAX_X, 0);
                    oys[k] = nuwa_ftm5_scale(static_cast<unsigned>(dec.anchor_y[idx]),
                                             NUWA_FTM5_SUPER_MAX_Y, NUWA_FTM5_HID_MAX_Y, 0);
                } else {
                    oxs[k] = xs[idx];
                    oys[k] = ys[idx];
                }
                omaj[k] = majors[idx]; omin[k] = minors[idx]; oplm[k] = 0u;
            }
            publishContacts(dec.active_count, oids, oxs, oys, false, omaj, omin, oplm);
        }
        for (unsigned k = 0u; k < dec.active_count; ++k) {
            const unsigned idx = static_cast<unsigned>(dec.active_indices[k]);
            oids[k] = ids[idx]; oxs[k] = xs[idx]; oys[k] = ys[idx];
            omaj[k] = majors[idx]; omin[k] = minors[idx]; oplm[k] = 0u;
        }
        hidDown = true;
        publishContacts(dec.active_count, oids, oxs, oys, false, omaj, omin, oplm);
        return;
    }

    if (dec.has_replay_tap) {
        int rids[1] = {static_cast<int>(dec.replay_id) + 1};
        int rxs[1] = {nuwa_ftm5_scale(static_cast<unsigned>(dec.replay_x), NUWA_FTM5_SUPER_MAX_X, NUWA_FTM5_HID_MAX_X, 0)};
        int rys[1] = {nuwa_ftm5_scale(static_cast<unsigned>(dec.replay_y), NUWA_FTM5_SUPER_MAX_Y, NUWA_FTM5_HID_MAX_Y, 0)};
        uint8_t rmaj[1] = {6u}, rmin[1] = {5u}, rplm[1] = {0u};
        publishContacts(1u, rids, rxs, rys, false, rmaj, rmin, rplm);
        IOSleep(16);
        publishContacts(0u, rids, rxs, rys);
        hidDown = false;
        return;
    }

    if (hidDown) {
        hidDown = false;
        publishContacts(0u, ids, xs, ys);
    }
}

void touchThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nuwa_touch");
    unsigned delayMs = 2000u, useRpmh = 1u, superRes = 1u, thpOff = 1u, flipX = 0u, flipY = 0u, useIrq = 1u, ttwBoot = 2u, ttwLp = 0u;
    (void)PE_parse_boot_argn("touch-delay-ms", &delayMs, sizeof(delayMs));
    (void)PE_parse_boot_argn("touch-rpmh", &useRpmh, sizeof(useRpmh));
    (void)PE_parse_boot_argn("touch-super", &superRes, sizeof(superRes));
    (void)PE_parse_boot_argn("touch-thp-off", &thpOff, sizeof(thpOff));
    (void)PE_parse_boot_argn("touch-flip-x", &flipX, sizeof(flipX));
    (void)PE_parse_boot_argn("touch-flip-y", &flipY, sizeof(flipY));
    (void)PE_parse_boot_argn("touch-irq", &useIrq, sizeof(useIrq));
    (void)PE_parse_boot_argn("tap-to-wake", &ttwBoot, sizeof(ttwBoot));
    (void)PE_parse_boot_argn("ttw-lp", &ttwLp, sizeof(ttwLp));
    unsigned forceSwSpi = 0u, touchSpiHz = NUWA_FTM5_HWSPI_DEFAULT_HZ;
    (void)PE_parse_boot_argn("touch-edge-filter", &gEdgeFilterEnabled, sizeof(gEdgeFilterEnabled));
    (void)PE_parse_boot_argn("touch-palm-major", &gEdgePalmMajor, sizeof(gEdgePalmMajor));
    (void)PE_parse_boot_argn("nuwa-touch-swspi", &forceSwSpi, sizeof(forceSwSpi));
    (void)PE_parse_boot_argn("touch-spi-hz", &touchSpiHz, sizeof(touchSpiHz));
    if (gEdgePalmMajor < 4u || gEdgePalmMajor > 63u) gEdgePalmMajor = NUWA_EDGE_KBD_PALM_MAJOR;
    nuwa_edge_filter_init(&gEdgeFilter);
    if (ttwBoot > 2u) ttwBoot = 2u;
    if (!gTtwLock) gTtwLock = IOSimpleLockAlloc();
    nuwa_ttw_init(&gTtw, static_cast<uint8_t>(ttwBoot));
    __atomic_store_n(&gTtwMode, ttwBoot, __ATOMIC_RELEASE);
    __atomic_store_n(&native_touch_ttw[0], ttwBoot, __ATOMIC_RELAXED);
    __atomic_store_n(&nuwa_touch_irq_ext[7], ttwBoot, __ATOMIC_RELAXED);
    if (delayMs) IOSleep(delayMs);

    TouchPins pins;
    native_touch_step = 1u;
    if (!mapRegion(kTlmmPa + kPinRst * kGpioStride, 2u * kGpioStride, pins.touch) ||
        !mapRegion(kTlmmPa + kPinMiso * kGpioStride, 4u * kGpioStride, pins.spi)) {
        unmapRegion(pins.spi);
        unmapRegion(pins.touch);
        native_touch_error = -12;
        return;
    }

    native_touch_step = 2u;
    pins.cfg(kPinCs, 0u, 2u, true, true);
    pins.cfg(kPinSck, 0u, 2u, true, false);
    pins.cfg(kPinMosi, 0u, 2u, true, false);
    pins.cfg(kPinMiso, 0u, 2u, false, false);
    pins.cfg(kPinIrq, 3u, 3u, false, false);
    pins.cfg(kPinRst, 3u, 3u, true, false);
    if (useRpmh) (void)rpmhEnableRails();
    if (!forceSwSpi) {
        (void)pins.initHwSpi(touchSpiHz);
    } else {
        IOLog("NuwaFtm5Touch: hwspi disabled by nuwa-touch-swspi=1\n");
    }
    native_touch_stage_done = 1u;

    pins.set(kPinRst, false);
    IOSleep(10);
    pins.set(kPinRst, true);
    IOSleep(50);

    const uint8_t fifoCmd[1] = {0x87u};
    uint8_t dummy = 0, evt[8] = {};
    for (unsigned i = 0; i < 40u; ++i) {
        pins.spiWriteRead(fifoCmd, 1, evt, 8, true, &dummy);
        if (evt[0] == 0x03u) break;
        IOSleep(10);
    }
    native_touch_stage_done = 2u;

    native_touch_step = 3u;
    uint8_t id[2] = {}, fw[2] = {}, d1 = 0, d2 = 0;
    hwregRead(pins, 0x20000000u, id, 2, &d1);
    hwregRead(pins, 0x20000004u, fw, 2, &d2);
    if (id[0] != 0x36u) {
        spi4ModeSet(pins);
        IOSleep(15);
        hwregRead(pins, 0x20000000u, id, 2, &d1);
        hwregRead(pins, 0x20000004u, fw, 2, &d2);
    }
    if (id[0] != 0x36u && pins.hwActive) {
        IOLog("NuwaFtm5Touch: hwspi chip id=%02x:%02x failed, retrying on sw spi\n", id[0], id[1]);
        pins.hwGuard.fell_back = 1u;
        pins.restoreSwSpi();
        spi4ModeSet(pins);
        IOSleep(15);
        hwregRead(pins, 0x20000000u, id, 2, &d1);
        hwregRead(pins, 0x20000004u, fw, 2, &d2);
    }
    if (id[0] != 0x36u) {
        IOLog("NuwaFtm5Touch: ST FTS not detected id=%02x:%02x\n", id[0], id[1]);
        native_touch_error = -19;
        return;
    }
    native_touch_stage_done = 3u;

    native_touch_step = 4u;
    const uint8_t loadSys[3] = {0xa4u, 0x06u, 0x01u};
    const uint8_t fbCmd[3] = {0xa7u, 0x00u, 0x00u};
    uint8_t sys[96] = {};
    pins.spiWrite(loadSys, sizeof(loadSys));
    IOSleep(20);
    pins.spiWriteRead(fbCmd, sizeof(fbCmd), sys, sizeof(sys), true, nullptr);
    const uint16_t sysFw = static_cast<uint16_t>(sys[16]) | (static_cast<uint16_t>(sys[17]) << 8);
    const uint16_t sysCfg = static_cast<uint16_t>(sys[20]) | (static_cast<uint16_t>(sys[21]) << 8);
    ftsDrain(pins, 32u);
    ftsStartSensing(pins, thpOff != 0u);
    ftsDrain(pins, 16u);
    nuwa_touch_diag[1] = (static_cast<uint32_t>(id[0]) << 8) | id[1];
    uint32_t recTier = NUWA_FTM5_TIER_REARM;
    unsigned ftm5Wd = 1u;
    PE_parse_boot_argn("nuwa-ftm5-wd", &ftm5Wd, sizeof ftm5Wd);
    nuwa_ftm5_watchdog wd = {};
    nuwa_ftm5_watchdog_reset(&wd, 0u);
    nuwa_ftm5_irq_guard irqGuard = {};
    nuwa_ftm5_irq_guard_reset(&irqGuard);
    bool irqMode = false;
    int attachRc = -78;
    if (useIrq && armcpu_spi_share) {
        volatile uint32_t *irqRegs = reinterpret_cast<volatile uint32_t *>(pins.touch.va + (kPinIrq - kPinRst) * kGpioStride);
        irqRegs[2] = kTouchIrqCfgMasked;
        irqRegs[3] = 0u;
        __asm__ volatile("dsb sy" ::: "memory");
        __atomic_store_n(&gTouchIrqRegs, irqRegs, __ATOMIC_RELEASE);
        for (unsigned tries = 0; tries < 40u; ++tries) {
            attachRc = armcpu_spi_share(kTlmmSummaryIntid, touchIrq, nullptr);
            if (attachRc != kIOReturnNotReady && attachRc != kIOReturnBadArgument) break;
            IOSleep(250);
        }
        if (attachRc == 0) {
            irqMode = true;
            armTouchIrqPin();
        }
    }
    __atomic_store_n(&nuwa_touch_irq_ext[2], irqMode ? 1u : 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&nuwa_touch_irq_ext[3], static_cast<uint32_t>(attachRc), __ATOMIC_RELAXED);
    IOLog("NuwaFtm5Touch: active id=%02x:%02x hwfw=%02x:%02x fw=%04x cfg=%04x super=%u thp-off=%u flip=%u/%u irq=%u rc=%d spi=%s hz=%u\n",
          id[0], id[1], fw[0], fw[1], sysFw, sysCfg, superRes, thpOff, flipX, flipY, irqMode ? 1u : 0u, attachRc,
          pins.spiModeLabel(), pins.hwActualHz);
    snprintf(nuwa_fts_row, sizeof(nuwa_fts_row),
             "FTS active id=%02x:%02x hwfw=%02x:%02x fw=%04x cfg=%04x irq=%u spi=%s",
             id[0], id[1], fw[0], fw[1], sysFw, sysCfg, irqMode ? 1u : 0u, pins.spiModeLabel());
    native_touch_stage_done = 4u;
    native_touch_step = 5u;

    nuwa_ftm5_state st;
    nuwa_ftm5_init(&st, static_cast<int>(superRes), static_cast<int>(flipX), static_cast<int>(flipY));
    {
        unsigned lw = 0, lh = 0, lbox = 0;
        PE_parse_boot_argn("fb-logical-w", &lw, sizeof lw);
        PE_parse_boot_argn("fb-logical-h", &lh, sizeof lh);
        PE_parse_boot_argn("dpu-letterbox", &lbox, sizeof lbox);
        if (lbox && lw == 1284u && lh == 2778u) {
            nuwa_ftm5_set_letterbox(&st, 1440, 3116);
        }
    }
    nanoseconds_to_absolutetime(16000000ULL, &gKeepalive.keepaliveIntervalAbs);
    nanoseconds_to_absolutetime(5000000000ULL, &gKeepalive.stuckTimeoutAbs);
    gKeepalive.lastHwEventAbs = mach_absolute_time();
    uint8_t fifo[NUWA_FTM5_MAX_EVENTS * 8];
    int ids[NUWA_FTM5_MAX_SLOTS], xs[NUWA_FTM5_MAX_SLOTS], ys[NUWA_FTM5_MAX_SLOTS];
    unsigned idleTicks = 0, enterLogs = 0, miscLogs = 0;
    bool wasDark = false;
    bool hidDown = false;
    bool ttwStuckDisarmed = false;
    uint32_t ttwEmptyLowStreak = 0u;
    uint32_t ttwRecoverTries = 0u;
    uint32_t ttwPrevContacts = 0u;
    int ttwLastX = 0, ttwLastY = 0;

    for (;;) {
        const uint32_t work = __atomic_exchange_n(&gTouchWork, 0u, __ATOMIC_ACQ_REL);
        const bool dispOn = __atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE);
        const uint32_t ttwMode = __atomic_load_n(&gTtwMode, __ATOMIC_ACQUIRE);
        if (!dispOn) {
            if (!wasDark) {
                wasDark = true;
                ttwStuckDisarmed = false;
                ttwEmptyLowStreak = 0u;
                ttwRecoverTries = 0u;
                const uint32_t activeCnt = static_cast<uint32_t>(__builtin_popcount(st.active_mask));
                if (st.active_mask != 0u || hidDown) {
                    st.active_mask = 0u;
                    hidDown = false;
                    publishContacts(0u, ids, xs, ys);
                }
                nuwa_edge_filter_init(&gEdgeFilter);
                ttwPrevContacts = 0u;
                if (gTtwLock) {
                    const IOInterruptState ls = IOSimpleLockLockDisableInterrupt(gTtwLock);
                    nuwa_ttw_on_display_power(&gTtw, 0u, touchNowNs(), activeCnt);
                    nuwa_ttw_sync_contacts_at_sleep(&gTtw, activeCnt);
                    IOSimpleLockUnlockEnableInterrupt(gTtwLock, ls);
                }
                if (ttwMode == 0u || !irqMode) {
                    disableTouchIrqPin();
                    static const uint8_t scanOff[3] = {0xa0u, 0x00u, 0x00u};
                    pins.spiWrite(scanOff, sizeof scanOff);
                } else {
                    if (ttwLp != 0u) {
                        static const uint8_t scanLp[3] = {0xa0u, 0x01u, 0x01u};
                        pins.spiWrite(scanLp, sizeof scanLp);
                    }
                    ftsDrain(pins, 16u);
                    armTouchIrqPin();
                }
            }
            if (ttwMode != 0u && irqMode && !ttwStuckDisarmed &&
                ((work & kWorkIrq) != 0u || pins.get(kPinIrq) == 0u)) {
                int gotSleepEvt = 0;
                int sleepReset = 0;
                bool emitWake = false;
                for (unsigned pass = 0u; pass < 8u; ++pass) {
                    pins.spiWriteRead(fifoCmd, 1, fifo, 8, true, nullptr);
                    if (fifo[0] == 0x00u || fifo[0] == 0xffu) break;
                    gotSleepEvt = 1;
                    ttwEmptyLowStreak = 0u;
                    unsigned rem = fifo[7] & 0x1fu;
                    if (rem > NUWA_FTM5_MAX_EVENTS - 1u) rem = NUWA_FTM5_MAX_EVENTS - 1u;
                    if (rem > 0u) pins.spiWriteRead(fifoCmd, 1, &fifo[8], rem * 8u, true, nullptr);
                    for (unsigned i = 0u; i < rem + 1u; ++i) {
                        const uint8_t *e = &fifo[i * 8u];
                        if (e[0] == 0x00u || e[0] == 0xffu) break;
                        (void)nuwa_ftm5_process_event(&st, e, &sleepReset);
                        int rids[NUWA_FTM5_MAX_SLOTS], rxs[NUWA_FTM5_MAX_SLOTS], rys[NUWA_FTM5_MAX_SLOTS];
                        const unsigned cnt = nuwa_ftm5_pack_raw(&st, rids, rxs, rys, NUWA_FTM5_MAX_SLOTS);
                        if (cnt > 0u) { ttwLastX = rxs[0]; ttwLastY = rys[0]; }
                        if (gTtwLock) {
                            const IOInterruptState ls = IOSimpleLockLockDisableInterrupt(gTtwLock);
                            const nuwa_ttw_action_t act =
                                nuwa_ttw_on_touch_xy(&gTtw, ttwPrevContacts, cnt, ttwLastX, ttwLastY, touchNowNs());
                            __atomic_store_n(&native_touch_ttw[2], gTtw.suppressed_reports, __ATOMIC_RELAXED);
                            if (act == NUWA_TTW_WAKE) {
                                emitWake = true;
                                __atomic_store_n(&native_touch_ttw[1], gTtw.wake_pulses, __ATOMIC_RELAXED);
                                __atomic_store_n(&native_touch_ttw[3],
                                                 (static_cast<uint32_t>(ttwLastX) << 16) | (static_cast<uint32_t>(ttwLastY) & 0xffffu),
                                                 __ATOMIC_RELAXED);
                            }
                            IOSimpleLockUnlockEnableInterrupt(gTtwLock, ls);
                        }
                        ttwPrevContacts = cnt;
                    }
                    if (pins.get(kPinIrq) != 0u) break;
                }
                if (sleepReset) {
                    (void)ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, true, &recTier);
                    if (gTtwLock) {
                        const IOInterruptState ls = IOSimpleLockLockDisableInterrupt(gTtwLock);
                        nuwa_ttw_on_controller_reset(&gTtw);
                        IOSimpleLockUnlockEnableInterrupt(gTtwLock, ls);
                    }
                    ttwPrevContacts = 0u;
                }
                if (!gotSleepEvt && pins.get(kPinIrq) == 0u) {
                    if (++ttwEmptyLowStreak >= 8u) {
                        ttwEmptyLowStreak = 0u;
                        if (++ttwRecoverTries <= 2u) {
                            (void)ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, true, &recTier);
                        } else {
                            ttwStuckDisarmed = true;
                            disableTouchIrqPin();
                        }
                    }
                }
                if (emitWake) {
                    if (&nuwa_backlight_prewake) nuwa_backlight_prewake();
                    if (&nuwa_cpufreq_display_power) nuwa_cpufreq_display_power(true);
                    if (&nuwa_gpu_display_power) nuwa_gpu_display_power(true);
                    if (&nuwa_thermal_display_power) nuwa_thermal_display_power(true);
                    if (&nuwa_bb_display_power) nuwa_bb_display_power(true);
                    if (&nuwa_cpufreq_wake) nuwa_cpufreq_wake();
                    if (&nuwa_gpu_dcvs_wake) nuwa_gpu_dcvs_wake();
                    const bool ok = (&sheng_buttons_press) ? sheng_buttons_press(1u << 1, 25u) : false;
                    if (!ok && !__atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE)) {
                        if (&nuwa_cpufreq_display_power) nuwa_cpufreq_display_power(false);
                        if (&nuwa_gpu_display_power) nuwa_gpu_display_power(false);
                        if (&nuwa_thermal_display_power) nuwa_thermal_display_power(false);
                        if (&nuwa_bb_display_power) nuwa_bb_display_power(false);
                    }
                }
                if (!ttwStuckDisarmed && !__atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE)) {
                    armTouchIrqPin();
                }
            }
            assert_wait((event_t)&gTouchWork, THREAD_UNINT);
            if (!__atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE) &&
                __atomic_load_n(&gTouchWork, __ATOMIC_ACQUIRE) == 0u) {
                thread_block(THREAD_CONTINUE_NULL);
            } else {
                clear_wait(current_thread(), THREAD_AWAKENED);
            }
            continue;
        }
        if (wasDark) {
            wasDark = false;
            disableTouchIrqPin();
            if (nuwa_ftm5_clear_contacts(&st)) publishContacts(0u, ids, xs, ys);
            native_touch_irq_stats[0] = native_touch_irq_stats[0] + 1u;
            const bool forceWakeRearm = (ttwMode == 0u || ttwLp != 0u || ttwStuckDisarmed);
            if (ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, forceWakeRearm, &recTier)) {
                native_touch_irq_stats[1] = native_touch_irq_stats[1] + 1u;
            }
            native_touch_irq_stats[2] = recTier;
            nuwa_ftm5_watchdog_reset(&wd, NUWA_FTM5_RECOVER_COOLDOWN);
            nuwa_ftm5_irq_guard_reset(&irqGuard);
            if (irqMode) __atomic_store_n(&nuwa_touch_irq_ext[2], 1u, __ATOMIC_RELAXED);
            gKeepalive.lastHwEventAbs = mach_absolute_time();
            idleTicks = 0;
        }
        if (__atomic_exchange_n(&gTouchForceRecover, 0u, __ATOMIC_ACQ_REL) != 0u) {
            disableTouchIrqPin();
            if (nuwa_ftm5_clear_contacts(&st) || hidDown) {
                hidDown = false;
                publishContacts(0u, ids, xs, ys);
            }
            nuwa_edge_filter_init(&gEdgeFilter);
            native_touch_irq_stats[3] = native_touch_irq_stats[3] + 1u;
            nuwa_touch_diag[3] = nuwa_touch_diag[3] + 1u;
            if (ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, true, &recTier)) {
                native_touch_irq_stats[1] = native_touch_irq_stats[1] + 1u;
            }
            native_touch_irq_stats[2] = recTier;
            nuwa_ftm5_watchdog_reset(&wd, NUWA_FTM5_RECOVER_COOLDOWN);
            nuwa_ftm5_irq_guard_reset(&irqGuard);
            if (irqMode) __atomic_store_n(&nuwa_touch_irq_ext[2], 1u, __ATOMIC_RELAXED);
            gKeepalive.lastHwEventAbs = mach_absolute_time();
            idleTicks = 0;
        }
        uint32_t irqLevel = pins.get(kPinIrq);
        nuwa_touch_diag[0] = irqLevel;
        bool irqLow = (irqLevel == 0u);
        int gotEvent = 0;
        int irqLowEmpty = 0;
        const bool needRead = irqMode
            ? ((work & kWorkIrq) != 0u || irqLow)
            : (irqLow || st.active_mask != 0u || (++idleTicks % 12u) == 0u);
        if (needRead) {
            const unsigned maxDrain = irqMode ? 16u : 1u;
            unsigned drained = 0u;
            for (unsigned pass = 0u; pass < maxDrain; ++pass) {
                native_touch_cost[0] = native_touch_cost[0] + 1u;
                native_touch_cost[1] = native_touch_cost[1] + 1u;
                const uint64_t readAt = mach_absolute_time();
                pins.spiWriteRead(fifoCmd, 1, fifo, 8, true, nullptr);
                if (fifo[0] != 0x00u && fifo[0] != 0xffu) {
                    gotEvent = 1;
                    ++drained;
                    unsigned rem = fifo[7] & 0x1fu;
                    if (rem > NUWA_FTM5_MAX_EVENTS - 1u) rem = NUWA_FTM5_MAX_EVENTS - 1u;
                    if (rem > 0u) pins.spiWriteRead(fifoCmd, 1, &fifo[8], rem * 8u, true, nullptr);
                    native_touch_cost[4] = native_touch_cost[4] + 1u;
                    native_touch_cost[7] = native_touch_cost[7] + static_cast<uint32_t>(boot_mach_us(mach_absolute_time() - readAt));
                    const uint64_t procAt = mach_absolute_time();
                    int dirty = 0, needReset = 0;
                    for (unsigned i = 0; i < rem + 1u; ++i) {
                        const uint8_t *e = &fifo[i * 8u];
                        if (e[0] == 0x00u || e[0] == 0xffu) break;
                        native_touch_frames = native_touch_frames + 1u;
                        const uint8_t hi = static_cast<uint8_t>(e[0] & 0xf0u);
                        if (hi != 0x10u && hi != 0x20u && hi != 0x30u && e[0] != 0x03u && miscLogs < 16u) {
                            ++miscLogs;
                            IOLog("NuwaFtm5Touch: evt#%u [%02x %02x %02x %02x %02x %02x %02x %02x]\n",
                                  miscLogs, e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7]);
                        }
                        if (hi == 0x10u && enterLogs < 16u) {
                            ++enterLogs;
                            IOLog("NuwaFtm5Touch: enter#%u [%02x %02x %02x %02x %02x %02x %02x %02x]\n",
                                  enterLogs, e[0], e[1], e[2], e[3], e[4], e[5], e[6], e[7]);
                        }
                        if (hi == 0x10u || hi == 0x20u || hi == 0x30u) {
                            gKeepalive.lastHwEventAbs = mach_absolute_time();
                            if (hi == 0x10u && &nuwa_panel_touch_wake) nuwa_panel_touch_wake();
                        }
                        if (nuwa_ftm5_process_event(&st, e, &needReset)) {
                            dirty = 1;
                            native_touch_valid = native_touch_valid + 1u;
                        }
                    }
                    if (needReset) {
                        IOLog("NuwaFtm5Touch: controller reset detected, recovering\n");
                        if (nuwa_ftm5_clear_contacts(&st) || hidDown) {
                            hidDown = false;
                            publishContacts(0u, ids, xs, ys);
                        }
                        nuwa_edge_filter_init(&gEdgeFilter);
                        native_touch_irq_stats[3] = native_touch_irq_stats[3] + 1u;
                        if (ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, true, &recTier)) {
                            native_touch_irq_stats[1] = native_touch_irq_stats[1] + 1u;
                        }
                        native_touch_irq_stats[2] = recTier;
                        nuwa_ftm5_watchdog_reset(&wd, NUWA_FTM5_RECOVER_COOLDOWN);
                        nuwa_ftm5_irq_guard_reset(&irqGuard);
                    }
                    if (dirty) {
                        publishFilteredState(st, hidDown);
                    }
                    native_touch_cost[5] = native_touch_cost[5] + 1u;
                    native_touch_cost[8] = native_touch_cost[8] + static_cast<uint32_t>(boot_mach_us(mach_absolute_time() - procAt));
                    if (irqMode && pins.get(kPinIrq) != 0u) break;
                } else {
                    if (pass == 0u && st.active_mask != 0u && gKeepalive.stuckTimeoutAbs &&
                        (mach_absolute_time() - gKeepalive.lastHwEventAbs) >= gKeepalive.stuckTimeoutAbs) {
                        st.active_mask = 0u;
                        gKeepalive.lastHwEventAbs = mach_absolute_time();
                        publishContacts(0u, ids, xs, ys);
                    } else if (pins.get(kPinIrq) == 0u) {
                        irqLowEmpty = 1;
                    }
                    break;
                }
            }
            if (drained > __atomic_load_n(&nuwa_touch_irq_ext[5], __ATOMIC_RELAXED)) {
                __atomic_store_n(&nuwa_touch_irq_ext[5], drained, __ATOMIC_RELAXED);
            }
        }
        irqLevel = pins.get(kPinIrq);
        nuwa_touch_diag[0] = irqLevel;
        irqLow = (irqLevel == 0u);
        if (irqMode) {
            if (!gotEvent && st.active_mask != 0u && gKeepalive.stuckTimeoutAbs &&
                (mach_absolute_time() - gKeepalive.lastHwEventAbs) >= gKeepalive.stuckTimeoutAbs) {
                st.active_mask = 0u;
                gKeepalive.lastHwEventAbs = mach_absolute_time();
                publishContacts(0u, ids, xs, ys);
            }
            const enum nuwa_ftm5_irq_action act =
                nuwa_ftm5_irq_guard_step(&irqGuard, gotEvent, irqLow ? 1 : 0, touchNowNs());
            __atomic_store_n(&nuwa_touch_irq_ext[4], irqGuard.total_empty_wakes, __ATOMIC_RELAXED);
            if (act == NUWA_FTM5_IRQ_REARM) {
                armTouchIrqPin();
            } else if (act == NUWA_FTM5_IRQ_RECOVER) {
                disableTouchIrqPin();
                if (nuwa_ftm5_clear_contacts(&st)) publishContacts(0u, ids, xs, ys);
                native_touch_irq_stats[3] = native_touch_irq_stats[3] + 1u;
                nuwa_touch_diag[3] = nuwa_touch_diag[3] + 1u;
                if (ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, true, &recTier)) {
                    native_touch_irq_stats[1] = native_touch_irq_stats[1] + 1u;
                }
                native_touch_irq_stats[2] = recTier;
                armTouchIrqPin();
            } else if (act == NUWA_FTM5_IRQ_FALLBACK_POLL) {
                disableTouchIrqPin();
                __atomic_store_n(&nuwa_touch_irq_ext[2], 2u, __ATOMIC_RELAXED);
            }
            maybeKeepalive(st);
            __atomic_store_n(&nuwa_touch_irq_ext[6], gKeepalive.keepalives, __ATOMIC_RELAXED);
            if (act == NUWA_FTM5_IRQ_REARM && !irqGuard.irq_tripped && st.active_mask == 0u) {
                assert_wait((event_t)&gTouchWork, THREAD_UNINT);
                if (__atomic_load_n(&gTouchWork, __ATOMIC_ACQUIRE) == 0u &&
                    __atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE)) {
                    thread_block(THREAD_CONTINUE_NULL);
                } else {
                    clear_wait(current_thread(), THREAD_AWAKENED);
                }
                continue;
            }
            uint64_t waitNs = 16000000ULL;
            if (act == NUWA_FTM5_IRQ_REARM && !irqGuard.irq_tripped && st.active_mask != 0u && gKeepalive.keepaliveIntervalAbs) {
                const uint64_t nowAbs = mach_absolute_time();
                uint64_t nextKeep = gKeepalive.lastPublishAbs + gKeepalive.keepaliveIntervalAbs;
                uint64_t nextStuck = gKeepalive.lastHwEventAbs + gKeepalive.stuckTimeoutAbs;
                uint64_t targetAbs = nextKeep < nextStuck ? nextKeep : nextStuck;
                if (targetAbs <= nowAbs) continue;
                uint64_t deltaAbs = targetAbs - nowAbs;
                absolutetime_to_nanoseconds(deltaAbs, &waitNs);
                if (waitNs > 16000000ULL) waitNs = 16000000ULL;
            }
            uint64_t deadline = 0;
            clock_interval_to_deadline(static_cast<uint32_t>(waitNs / 1000000ULL + 1ULL), kMillisecondScale, &deadline);
            assert_wait_deadline((event_t)&gTouchWork, THREAD_UNINT, deadline);
            if (__atomic_load_n(&gTouchWork, __ATOMIC_ACQUIRE) == 0u &&
                __atomic_load_n(&gTouchDisplayOn, __ATOMIC_ACQUIRE)) {
                thread_block(THREAD_CONTINUE_NULL);
            } else {
                clear_wait(current_thread(), THREAD_AWAKENED);
            }
            continue;
        }
        const int wdAct = ftm5Wd ? nuwa_ftm5_watchdog_tick(&wd, st.active_mask != 0u, gotEvent, irqLowEmpty) : 0;
        if (wdAct != 0) {
            const bool forceRearm = (wdAct == 2);
            if (wdAct == 1) {
                nuwa_touch_diag[2] = nuwa_touch_diag[2] + 1u;
            }
            if (forceRearm) {
                if (nuwa_ftm5_clear_contacts(&st)) publishContacts(0u, ids, xs, ys);
            }
            const bool ok = ftsRecoverController(pins, useRpmh != 0u, thpOff != 0u, forceRearm, &recTier);
            if (forceRearm || recTier != NUWA_FTM5_TIER_REARM || !ok) {
                native_touch_irq_stats[3] = native_touch_irq_stats[3] + 1u;
                nuwa_touch_diag[3] = nuwa_touch_diag[3] + 1u;
                native_touch_irq_stats[2] = recTier;
                if (ok) {
                    native_touch_irq_stats[1] = native_touch_irq_stats[1] + 1u;
                }
                nuwa_ftm5_watchdog_reset(&wd, NUWA_FTM5_RECOVER_COOLDOWN);
                IOLog("NuwaFtm5Touch: watchdog act=%d tier=%u ok=%u\n", wdAct, recTier, ok ? 1u : 0u);
            }
        }
        maybeKeepalive(st);
        IOSleep(st.active_mask != 0u ? 2u : 4u);
    }
}

}  // namespace

extern "C" IOReturn nuwa_hid_send_1finger(bool tip, uint16_t x, uint16_t y, uint8_t contact_id, uint8_t count) {
    if (!__atomic_load_n(&gTouchSink, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&nuwa_hid_rpt_err, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&nuwa_hid_rpt_last_err, kIOReturnNotReady, __ATOMIC_RELAXED);
        return kIOReturnNotReady;
    }
    const uint32_t hx = x > 0x7fffu ? 0x7fffu : x;
    const uint32_t hy = y > 0x7fffu ? 0x7fffu : y;
    const int tx = static_cast<int>((hx * 30479u + 16383u) / 32767u);
    const int ty = static_cast<int>((hy * 20319u + 16383u) / 32767u);
    int ids[1] = {static_cast<int>(contact_id)};
    int xs[1] = {tx};
    int ys[1] = {ty};
    const bool active = (tip && count);
    __atomic_store_n(&gSyntheticTouchActive, active ? 1u : 0u, __ATOMIC_RELEASE);
    publishContacts(active ? 1u : 0u, ids, xs, ys, false);
    __atomic_fetch_add(&nuwa_hid_rpt_ok, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&nuwa_hid_rpt_last_err, kIOReturnSuccess, __ATOMIC_RELAXED);
    return kIOReturnSuccess;
}

extern "C" void native_touch_probe(void) {
    unsigned stage = 0;
    if (!PE_parse_boot_argn("touch", &stage, sizeof(stage)) || stage < 1u || native_touch_stage_req) return;
    native_touch_stage_req = stage > 4u ? 4u : stage;
    thread_t thread = nullptr;
    if (kernel_thread_start(touchThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    else native_touch_error = -12;
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// Xiaomi 13 Pro (nuwa, SM8550) camera sensor power-up, TLMM I2C Chip ID probe,
// and SM8550 CSIPHY/CSID-Lite780/VFE-Lite0 live RAW10 DMA streaming.
//
// Architecture & SM8550 CamSS sequence reused from:
//   Kerfand-UniXNU-fuxi/package/FuxiCamSensorProbe.cpp
//   (BSD-2-Clause-Patent / scyx2611/fuxi-ios MIT).
// ALL sensor pins, CSIPHY indices (wide=2, front=4, ultra=5, tele=3), and PMIC
// voltages come strictly from stock nuwa OS4.0.2.0.XMBCNXM dtbo.img +
// vendor_boot_b.img base Kalama DTB via NuwaCamProbeCore.h.
//
// Default-OFF gated: runs ONLY when boot-arg nuwa-cam-probe=1 or camera=1 is set.
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <string.h>
extern "C" {
#include "QcomRpmh.h"
#include "TouchBoard.h"
#include "SmmuBypass.h"
}
#include "AppsSmmuLock.h"
#include "NuwaCamProbeCore.h"
#include "NuwaCamRegs.h"
#include "NuwaCamS5kjn1Tables.h"
#include "NuwaCamAecCore.h"

extern "C" {
// [0] stage (0 off, 1 running, 2 done, <0 err), [1] ack_mask (bit per cell_index),
// [2] wide id, [3] front id, [4] ultra id, [5] tele id, [6] last err, [7] probed count
volatile int32_t native_cam_probe_stats[8];
char native_cam_probe_text[256] = "CAM off";

void nuwa_cam_status_row(char *buf, size_t cap) {
    if (!buf || !cap) return;
    snprintf(buf, cap, "%s", native_cam_probe_text);
}
}

namespace {
constexpr uint64_t kCmdDbPhys  = 0x81c60000ULL;
constexpr size_t   kCmdDbSize  = 0x20000u;
constexpr uint64_t kRscPhys    = 0x17a20000ULL;
constexpr uint64_t kGccWindow  = 0x00124000ULL; // GCC 0x100000 + 0x24000
constexpr uint32_t kGccCamAhb  = 0x2004u;
constexpr uint32_t kGccCamXo   = 0x2028u;
constexpr uint64_t kTlmmBase   = 0x0f100000ULL;
constexpr uint64_t kCamCcBase  = 0x0ade0000ULL;
constexpr uint32_t kTitanGdscr = 0x14058u;
constexpr uint32_t kGdscClk    = 0x1419cu;

// RPMh regulator modes (SM8550 PMIC)
constexpr uint32_t kModeHpm     = 7u;
constexpr uint32_t kModeBobAuto = 6u;

// nuwa stock DTBO csiphy-sd-index: wide=2, front=4, ultra=5, tele=3
constexpr uint32_t kPhyIdx[4] = {2u, 4u, 5u, 3u};

// Exact SM8550 camcc offsets for CSIPHY 0..5 (from mainline camcc-sm8550.c)
constexpr uint32_t kPhyTimerRcg[6]  = {0x15980u, 0x15ab8u, 0x15becu, 0x15d20u, 0x15e54u, 0x15f88u};
constexpr uint32_t kPhyTimerCbcr[6] = {0x15aacu, 0x15be4u, 0x15d18u, 0x15e4cu, 0x15f80u, 0x160b4u};
constexpr uint32_t kPhyClkCbcr[6]   = {0x15ab0u, 0x15be8u, 0x15d1cu, 0x15e50u, 0x15f84u, 0x160b8u};

// Persistent 24 MiB contiguous DMA buffer for VFE-Lite0 RDI0 WM0 (fits S5KJN1 5104x2296 = 11.18 MiB/slot)
constexpr size_t kCamDmaBytes = 24u * 1024u * 1024u;

struct Region {
    IOMemoryMap *map = nullptr;
    uintptr_t va = 0;
};

bool mapRegion(uint64_t pa, uint64_t bytes, Region &r) {
    IODeviceMemory *d = IODeviceMemory::withRange(pa, bytes);
    r.map = d ? d->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (d) d->release();
    r.va = r.map ? static_cast<uintptr_t>(r.map->getVirtualAddress()) : 0;
    return r.va != 0;
}

void unmapRegion(Region &r) {
    if (r.map) { r.map->release(); r.map = nullptr; }
    r.va = 0;
}

inline uint32_t rd32(uintptr_t b, uint32_t o) {
    uint32_t v = *reinterpret_cast<volatile uint32_t *>(b + o);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

inline void wr32(uintptr_t b, uint32_t o, uint32_t v) {
    __asm__ volatile("dsb st" ::: "memory");
    *reinterpret_cast<volatile uint32_t *>(b + o) = v;
    __asm__ volatile("dsb st" ::: "memory");
}

bool waitBits(uintptr_t b, uint32_t o, uint32_t mask, uint32_t want, unsigned us) {
    for (unsigned i = 0; i <= us; i += 10) {
        if ((rd32(b, o) & mask) == want) return true;
        IODelay(10);
    }
    return (rd32(b, o) & mask) == want;
}

bool branchOn(uintptr_t base, uint32_t o) {
    const uint32_t v = rd32(base, o);
    if ((v & 2u) ? (v & 1u) : !(v & (1u << 31))) return true;
    wr32(base, o, v | 1u);
    return (rd32(base, o) & 2u) ? true : waitBits(base, o, 1u << 31, 0u, 2000u);
}

void setRcgCfg(uintptr_t b, uint32_t rcg, uint32_t cfg) {
    wr32(b, rcg + 4u, cfg);
    wr32(b, rcg, rd32(b, rcg) | 1u);
    (void)waitBits(b, rcg, 1u, 0u, 2000u);
}

bool enableCamPll0(uintptr_t camcc) {
    if (rd32(camcc, 0x0u) & (1u << 31)) {
        wr32(camcc, 0x18u, rd32(camcc, 0x18u) | 0x07u); // ensure MAIN|EVEN|ODD enabled for CSI4/5
        return true;
    }
    wr32(camcc, 0x00u, 0x00000000u);
    wr32(camcc, 0x04u, 0x00000000u);
    wr32(camcc, 0x10u, 0x3eu);       // L_VAL = 62 (1200 MHz)
    wr32(camcc, 0x14u, 0x8000u);
    wr32(camcc, 0x18u, 0x00008407u); // MAIN|EVEN|ODD enabled (ODD required by CSI4/5 timer)
    wr32(camcc, 0x1cu, 0x00000005u);
    wr32(camcc, 0x20u, 0x20485699u);
    wr32(camcc, 0x24u, 0x00182261u);
    wr32(camcc, 0x28u, 0x82aa299cu);
    wr32(camcc, 0x2cu, 0x00000000u);
    wr32(camcc, 0x30u, 0x00000003u);
    wr32(camcc, 0x34u, 0x00009000u);
    wr32(camcc, 0x38u, 0x00000034u);
    wr32(camcc, 0x00u, 0x00000004u);
    wr32(camcc, 0x04u, 0x00000001u);
    if (!waitBits(camcc, 0x00u, 1u << 31, 1u << 31, 5000u)) return false;
    wr32(camcc, 0x00u, 0x00000005u);
    return true;
}

// Vote one RPMh regulator rail through TCS 2 under AppsSmmuLock.
// Never call with on=0 on shared rails (enforced by nuwa_cam_rail_is_shared).
int voteCamRail(const uint8_t *cmdDbCopy, const char *name, uint32_t mv, uint32_t mode, int on) {
    if (!cmdDbCopy || !name) return -22;
    if (!on && nuwa_cam_rail_is_shared(name)) return 0; // safety invariant
    if (on && mv == 0u) return -34; // refuse unverified voltage

    QcomRpmhResource res = {};
    if (qcom_cmd_db_find(cmdDbCopy, kCmdDbSize, name, &res) != 0) return -2;

    Region rsc;
    if (!mapRegion(kRscPhys, 0x10000u, rsc)) return -12;
    const QcomRscLayout layout = qcom_rsc_layout(rd32(rsc.va, 0));
    int rc = 0;
    {
        AppsSmmuLock tcsOwner;
        if (!tcsOwner.ready()) {
            rc = -16;
        } else {
            uint32_t addresses[3], values[3];
            unsigned count = 0;
            if (on) {
                addresses[count] = res.address;      values[count++] = mv;
                addresses[count] = res.address + 8u; values[count++] = mode;
                addresses[count] = res.address + 4u; values[count++] = 1u;
            } else {
                addresses[count] = res.address + 4u; values[count++] = 0u;
            }
            QcomRpmhWrite writes[16];
            const unsigned n = qcom_rpmh_active_request(&layout, 2, addresses, values, count, writes, 16);
            for (unsigned i = 0; i < n; ++i) wr32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
            IOSleep(2);
            const unsigned m = qcom_rpmh_finish(&layout, 2, writes, 16);
            for (unsigned i = 0; i < m; ++i) wr32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
        }
    }
    unmapRegion(rsc);
    return rc;
}

int voteSensorRails(const uint8_t *cmdDb, const NuwaCamSensorSpec &s, int on) {
    struct RailReq { const char *name; uint32_t mv; uint32_t mode; };
    const RailReq reqs[] = {
        {s.bob_rail,  s.bob_mv,  kModeBobAuto},
        {s.vio_rail,  s.vio_mv,  kModeHpm},
        {s.vdig_rail, s.vdig_mv, kModeHpm},
        {s.vana_rail, s.vana_mv, kModeHpm},
        {s.vaf_rail,  s.vaf_mv,  kModeHpm},
    };
    if (on) {
        for (unsigned i = 0; i < 5u; ++i) {
            if (!reqs[i].name) continue;
            int rc = voteCamRail(cmdDb, reqs[i].name, reqs[i].mv, reqs[i].mode, 1);
            if (rc != 0) return rc;
            IOSleep(2);
        }
    } else {
        for (int i = 4; i >= 0; --i) {
            if (reqs[i].name && !nuwa_cam_rail_is_shared(reqs[i].name)) {
                (void)voteCamRail(cmdDb, reqs[i].name, 0u, 0u, 0);
                IOSleep(2);
            }
        }
    }
    return 0;
}

// TLMM open-drain bit-bang I2C (no CCI clocks needed for sensor identification or register writes).
uintptr_t gTlmm = 0;
struct Bus { uint16_t sda, scl; unsigned stuck; };

uint32_t ctlOf(unsigned g) { return rd32(gTlmm, g * 0x1000u); }
uint32_t pinCtl(uint32_t found, unsigned func, unsigned ma, unsigned pull, bool out) {
    const uint32_t egpio = (found & (1u << 11)) ? (1u << 11) | (1u << 12) : 0u;
    return egpio | (out ? 1u << 9 : 0u) | (((ma / 2u - 1u) & 7u) << 6) | ((func & 0xfu) << 2) | (pull & 3u);
}
void pinOut(unsigned g, bool high) {
    wr32(gTlmm, g * 0x1000u + 4u, high ? 2u : 0u);
    wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0u, 2u, 0u, true));
}
void line(unsigned g, bool high) {
    wr32(gTlmm, g * 0x1000u, pinCtl(ctlOf(g), 0u, 2u, 3u, !high));
}
bool level(unsigned g) { return (rd32(gTlmm, g * 0x1000u + 4u) & 1u) != 0; }
void half() { IODelay(5); }
bool sclHigh(Bus &b) {
    line(b.scl, true);
    for (unsigned w = 0; !level(b.scl); ++w) {
        if (w > 200u) { b.stuck++; return false; }
        half();
    }
    return true;
}
void i2cStart(Bus &b) { line(b.sda, true); (void)sclHigh(b); half(); line(b.sda, false); half(); line(b.scl, false); half(); }
void i2cStop(Bus &b) { line(b.sda, false); half(); (void)sclHigh(b); half(); line(b.sda, true); half(); }
int i2cBit(Bus &b, int out) {
    line(b.sda, out != 0); half();
    if (!sclHigh(b)) return -1;
    half();
    const int in = level(b.sda) ? 1 : 0;
    line(b.scl, false);
    return in;
}
int writeByte(Bus &b, uint8_t v) {
    for (int i = 7; i >= 0; --i) if (i2cBit(b, (v >> i) & 1) < 0) return -1;
    const int a = i2cBit(b, 1);
    return a < 0 ? -1 : !a;
}
int readByte(Bus &b, bool more) {
    unsigned v = 0;
    for (int i = 0; i < 8; ++i) {
        const int x = i2cBit(b, 1);
        if (x < 0) return -1;
        v = (v << 1) | static_cast<unsigned>(x);
    }
    return i2cBit(b, !more) < 0 ? -1 : static_cast<int>(v);
}
bool i2cIdle(Bus &b) { line(b.sda, true); line(b.scl, true); half(); return level(b.sda) && level(b.scl); }
bool i2cAck(Bus &b, uint8_t a) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    const int r = writeByte(b, static_cast<uint8_t>(a << 1));
    i2cStop(b);
    return r == 1;
}
bool read16(Bus &b, uint8_t a, uint16_t reg, uint8_t *in, unsigned n) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    bool ok = writeByte(b, static_cast<uint8_t>(a << 1)) == 1 &&
              writeByte(b, static_cast<uint8_t>(reg >> 8)) == 1 &&
              writeByte(b, static_cast<uint8_t>(reg & 0xffu)) == 1;
    if (ok) { i2cStart(b); ok = writeByte(b, static_cast<uint8_t>((a << 1) | 1u)) == 1; }
    for (unsigned i = 0; ok && i < n; ++i) {
        const int v = readByte(b, i + 1u < n);
        if (v < 0) ok = false; else in[i] = static_cast<uint8_t>(v);
    }
    i2cStop(b);
    return ok;
}
bool write16(Bus &b, uint8_t a, uint16_t reg, uint8_t v) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    const bool ok = writeByte(b, static_cast<uint8_t>(a << 1)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg >> 8)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg & 0xffu)) == 1 &&
                    writeByte(b, v) == 1;
    i2cStop(b);
    return ok;
}
bool write16_2(Bus &b, uint8_t a, uint16_t reg, uint16_t v) {
    if (!i2cIdle(b)) return false;
    i2cStart(b);
    const bool ok = writeByte(b, static_cast<uint8_t>(a << 1)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg >> 8)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(reg & 0xffu)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(v >> 8)) == 1 &&
                    writeByte(b, static_cast<uint8_t>(v & 0xffu)) == 1;
    i2cStop(b);
    return ok;
}
unsigned applyRegs(Bus &b, uint8_t slave, const CamReg16 *regs, size_t n) {
    unsigned ok = 0;
    for (size_t i = 0; i < n; ++i) {
        const bool w = (regs[i].bytes == 2) ? write16_2(b, slave, regs[i].reg, regs[i].val)
                                            : write16(b, slave, regs[i].reg, static_cast<uint8_t>(regs[i].val));
        if (w) ++ok;
        if (regs[i].delayMs) IOSleep(regs[i].delayMs);
    }
    return ok;
}

unsigned applyS5kRegs(Bus &b, uint8_t slave, const NuwaS5kReg *regs, size_t n) {
    unsigned ok = 0;
    for (size_t i = 0; i < n; ++i) {
        const bool w = (regs[i].width == 2u) ? write16_2(b, slave, regs[i].reg, regs[i].val)
                                             : write16(b, slave, regs[i].reg, static_cast<uint8_t>(regs[i].val));
        if (w) ++ok;
    }
    return ok;
}

// ---------- Phase 3/4 live DMA state ----------
static constexpr size_t kCamSlotStride = 0xBF0000u; // 11.9375 MiB per ping-pong slot (fits S5KJN1 5104*2296 = 11.18 MiB)
static constexpr size_t kCamCtrlOffset = 0x17E0000u; // 2 * kCamSlotStride; leaves 128 KiB ctrl tail in 24 MiB pool
static constexpr uint32_t kCamCtrlMagic = 0x4E574332u; // "NWC2"
struct NuwaCamDmaCtrl {
    volatile uint32_t magic;
    volatile uint32_t latestReadySlot;
    volatile uint32_t frameSeq;
    volatile uint32_t bayerOrder; // 0 = BGGR (OV32C), 1 = GRBG (S5KJN1)
    volatile uint32_t sensorId;   // 1 = OV32C, 2 = Ultra S5KJN1, 3 = Tele S5KJN1
    volatile uint32_t generation; // monotonically incremented per stream_start
    volatile uint32_t width;
    volatile uint32_t height;
    volatile uint32_t stride;
};
uint32_t gStreamGen = 0u;
IOLock *gStreamLock = nullptr;
IOBufferMemoryDescriptor *gCamDmaBuf = nullptr;
IOMemoryMap *gCamDmaUncachedMap = nullptr;
uint8_t *gCamDmaUncachedVa = nullptr;
uint64_t gCamDmaPa = 0;
uint32_t gWriteSlot = 0;
uint8_t *gCmdDbCache = nullptr;
int32_t gStreamActive = 0, gWorkerRunning = 0;
uint32_t gActiveSensor = 0xffffffffu, gActiveMode = 0xffffffffu;
uint32_t gActiveW = 3264u, gActiveH = 1836u, gActiveStride = 4080u;
uint8_t gActiveSlave = 0x10u;
bool gActiveIsS5k = false;
NuwaCamAecState gAecState{};
uint32_t gAecExp = 0x0520u, gAecGain = 0x0100u;
uint32_t gAecAvg = 0, gAecMax = 0, gAecNz = 0;
Region gLiveGcc{}, gLiveTlmm{}, gLiveCamcc{}, gLivePhy{}, gLiveCsid{}, gLiveVfe{};

struct StreamGuard {
    StreamGuard() { if (gStreamLock) IOLockLock(gStreamLock); }
    ~StreamGuard() { if (gStreamLock) IOLockUnlock(gStreamLock); }
};

bool ensureCmdDbCopy() {
    if (gCmdDbCache) return true;
    uint8_t *copy = static_cast<uint8_t *>(IOMallocData(kCmdDbSize));
    if (!copy) return false;
    Region dbWin{};
    if (!mapRegion(kCmdDbPhys, kCmdDbSize, dbWin)) {
        IOFreeData(copy, kCmdDbSize);
        return false;
    }
    for (size_t i = 0; i < kCmdDbSize; i += 4u) {
        const uint32_t w = rd32(dbWin.va, static_cast<uint32_t>(i));
        memcpy(copy + i, &w, 4u);
    }
    unmapRegion(dbWin);
    gCmdDbCache = copy;
    return true;
}

static bool gCamSmmuReady = false;

bool ensureCamDmaReady() {
    if (gCamDmaBuf && gCamDmaPa && gCamSmmuReady) return true;
    if (!gCamDmaBuf || !gCamDmaPa) {
        gCamDmaBuf = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
            kernel_task,
            static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
            kCamDmaBytes, 0xFFFFFFFFFFULL & ~static_cast<uint64_t>(PAGE_MASK));
        if (!gCamDmaBuf) return false;
        if (gCamDmaBuf->prepare() != kIOReturnSuccess) {
            gCamDmaBuf->release();
            gCamDmaBuf = nullptr;
            return false;
        }
        gCamDmaPa = gCamDmaBuf->getPhysicalAddress();
        if (!gCamDmaPa) return false;
        gCamDmaUncachedMap = gCamDmaBuf->createMappingInTask(
            kernel_task, 0, static_cast<IOOptionBits>(kIOMapAnywhere) | static_cast<IOOptionBits>(kIOMapInhibitCache));
        gCamDmaUncachedVa = gCamDmaUncachedMap
            ? reinterpret_cast<uint8_t *>(gCamDmaUncachedMap->getVirtualAddress())
            : static_cast<uint8_t *>(gCamDmaBuf->getBytesNoCopy());
    }

    auto smmuRd = [](void *ctx, unsigned o) -> uint32_t { return rd32(reinterpret_cast<uintptr_t>(ctx), o); };
    auto smmuWr = [](void *ctx, unsigned o, uint32_t v) { wr32(reinterpret_cast<uintptr_t>(ctx), o, v); };
    Region smmu{};
    bool smmuOk = false;
    if (mapRegion(TB_APPS_SMMU_BASE, TB_APPS_SMMU_SIZE, smmu)) {
        AppsSmmuLock smmuLock;
        if (smmuLock.ready()) {
            struct smmu_io io = {reinterpret_cast<void *>(smmu.va), smmuRd, smmuWr};
            static const uint16_t kCamSids[2] = {0x800u, 0x820u};
            smmuOk = true;
            for (uint16_t sid : kCamSids) {
                struct smmu_plan plan = smmu_plan_bypass(&io, sid, gCamDmaPa, kCamDmaBytes);
                if (plan.error || smmu_configure_bypass(&io, &plan, sid)) smmuOk = false;
            }
        }
        unmapRegion(smmu);
    }
    gCamSmmuReady = smmuOk;
    IOLog("[nuwa-cam] dma=0x%llx sz=%zu smmu=%d\n", gCamDmaPa, kCamDmaBytes, smmuOk ? 1 : 0);
    return smmuOk;
}

void configureWriter(unsigned phyId, bool cphy, unsigned stride, unsigned h) {
    wr32(gLiveCsid.va, 0x0cu, 0x11u);
    wr32(gLiveCsid.va, 0x10u, 0x05u);
    (void)waitBits(gLiveCsid.va, 0x7cu, 1u, 1u, 10000u);
    wr32(gLiveCsid.va, 0x80u, 0xffffffffu);
    wr32(gLiveCsid.va, 0x90u, 0xffffffffu);
    wr32(gLiveCsid.va, 0xa0u, 0xffffffffu);
    wr32(gLiveCsid.va, 0xf0u, 0xffffffffu);
    wr32(gLiveCsid.va, 0x84u, 0xffffffffu);
    wr32(gLiveCsid.va, 0x94u, 0xffffffffu);
    wr32(gLiveCsid.va, 0xa4u, 0xffffffffu);
    wr32(gLiveCsid.va, 0xf4u, 0xffffffffu);
    wr32(gLiveCsid.va, 0x14u, 1u);
    const uint32_t rxCfg = ((phyId + 1u) << 20) |
        (cphy ? ((1u << 24) | 0x2102u) : 0x32103u);
    wr32(gLiveCsid.va, 0x200u, rxCfg);
    wr32(gLiveCsid.va, 0x204u, 1u);
    wr32(gLiveCsid.va, 0x500u, (1u << 6) | (1u << 8) | (0xfu << 12) | (0x2bu << 16));
    wr32(gLiveCsid.va, 0x510u, 0x85e0u);
    wr32(gLiveCsid.va, 0x548u, 1u);
    wr32(gLiveCsid.va, 0x54cu, 0u);
    wr32(gLiveCsid.va, 0x504u, 0u);
    wr32(gLiveCsid.va, 0x500u, (1u << 6) | (1u << 8) | (0xfu << 12) | (0x2bu << 16) | (1u << 31));
    wr32(gLiveCsid.va, 0x514u, 0x9u); // CSID Lite 780 RDI0 ERR_RECOVERY_CFG0
    wr32(gLiveCsid.va, 0x504u, 1u);
    wr32(gLiveVfe.va, 0x208u, 0x7FFFFFFu);
    wr32(gLiveVfe.va, 0x2dcu, 0x0u);
    wr32(gLiveVfe.va, 0x404u, static_cast<uint32_t>(gCamDmaPa >> 8));
    wr32(gLiveVfe.va, 0x408u, (stride * h) >> 8);
    wr32(gLiveVfe.va, 0x40cu, 0xFFFFu);
    wr32(gLiveVfe.va, 0x414u, 0xFFFFu);
    wr32(gLiveVfe.va, 0x418u, 0x0u);
    wr32(gLiveVfe.va, 0x430u, 0x0u);
    wr32(gLiveVfe.va, 0x434u, 0x1u);
    wr32(gLiveVfe.va, 0x438u, 0x0u);
    wr32(gLiveVfe.va, 0x43cu, 0x1u);
    wr32(gLiveVfe.va, 0x460u, 0x1u);
    wr32(gLiveVfe.va, 0x464u, 0xFFFFFFFFu);
    wr32(gLiveVfe.va, 0x400u, 0x10001u);
    wr32(gLiveCsid.va, 0x18u, (1u << 4) | (1u << 20));
}

void aecStep(uint32_t slot) {
    if (!gCamDmaUncachedVa || !gLiveTlmm.va || gActiveSensor >= NUWA_CAM_SENSOR_COUNT) return;
    gTlmm = gLiveTlmm.va;
    const uint8_t *src = gCamDmaUncachedVa + static_cast<size_t>(slot & 1u) * kCamSlotStride;
    uint32_t sum = 0, cnt = 0, mx = 0, nz = 0;
    const uint32_t y0 = (gActiveH * 3u) / 8u, y1 = (gActiveH * 5u) / 8u;
    const uint32_t x0 = (gActiveW * 3u) / 8u, x1 = (gActiveW * 5u) / 8u;
    const uint32_t ys = (y1 - y0) / 8u ? (y1 - y0) / 8u : 1u;
    const uint32_t xs = (x1 - x0) / 8u ? (x1 - x0) / 8u : 1u;
    for (uint32_t y = y0; y < y1; y += ys) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(gActiveStride);
        for (uint32_t x = x0; x < x1; x += xs) {
            const uint32_t v = src[row + ((static_cast<size_t>(x >> 2)) * 5u) + (x & 3u)];
            sum += v;
            if (v > mx) mx = v;
            if (v != 0u) ++nz;
            ++cnt;
        }
    }
    const uint32_t avg = cnt ? (sum / cnt) : 16u;
    gAecAvg = avg;
    gAecMax = mx;
    gAecNz = nz;
    const NuwaCamSensorSpec &s = kNuwaCamSensors[gActiveSensor];
    Bus b = {s.sda_gpio, s.scl_gpio, 0};
    if (gActiveIsS5k) {
        if (!nuwa_cam_aec_step(&gAecState, avg, 96u)) return;
        (void)write16_2(b, gActiveSlave, 0x0202u, static_cast<uint16_t>(gAecState.exposure_lines));
        (void)write16_2(b, gActiveSlave, 0x0204u, static_cast<uint16_t>(gAecState.gain_reg));
        gAecExp = gAecState.exposure_lines;
        gAecGain = gAecState.gain_reg;
        return;
    }
    if (gActiveSensor != 1u) return;
    const uint32_t maxExp = 0x0a20u; // OV32C <= VTS 0x0a36
    const uint32_t maxGain = 0x0c00u; // OV32C 2x2 binned analog PGA safe cap (12.0x <= 15.5x hw ceiling)
    uint32_t exp = gAecExp, gain = gAecGain;
    if (avg < 80u) {
        if (exp < maxExp) exp = (exp * 5u) / 4u + 16u;
        else if (gain < maxGain) gain = (gain * 5u) / 4u + 16u;
        if (exp > maxExp) exp = maxExp;
        if (gain > maxGain) gain = maxGain;
    } else if (avg > 112u) {
        if (gain > 0x0100u) gain = (gain * 4u) / 5u;
        else if (exp > 0x0020u) exp = (exp * 4u) / 5u;
        if (gain < 0x0100u) gain = 0x0100u;
        if (exp < 0x0020u) exp = 0x0020u;
    } else {
        return;
    }
    if (exp == gAecExp && gain == gAecGain) return;
    (void)write16(b, gActiveSlave, 0x3208u, 0x00u);
    (void)write16(b, gActiveSlave, 0x3500u, 0x00u);
    (void)write16(b, gActiveSlave, 0x3501u, static_cast<uint8_t>((exp >> 8) & 0xffu));
    (void)write16(b, gActiveSlave, 0x3502u, static_cast<uint8_t>(exp & 0xffu));
    (void)write16(b, gActiveSlave, 0x3508u, static_cast<uint8_t>((gain >> 8) & 0x1fu));
    (void)write16(b, gActiveSlave, 0x3509u, static_cast<uint8_t>(gain & 0xffu));
    (void)write16(b, gActiveSlave, 0x3208u, 0x10u);
    (void)write16(b, gActiveSlave, 0x3208u, 0xa0u);
    gAecExp = exp;
    gAecGain = gain;
}

void liveStreamLoop(void *, wait_result_t) {
    unsigned tick = 0, done = 0;
    const uint64_t start = mach_absolute_time();
    uint64_t lastAec = 0, lastReport = 0;
    auto *ctrl = gCamDmaUncachedVa
        ? reinterpret_cast<NuwaCamDmaCtrl *>(gCamDmaUncachedVa + kCamCtrlOffset)
        : nullptr;
    while (__atomic_load_n(&gStreamActive, __ATOMIC_ACQUIRE)) {
        const uintptr_t c = gLiveCsid.va;
        const unsigned top = rd32(c, 0x7cu), rx = rd32(c, 0x9cu);
        const unsigned buf = rd32(c, 0x8cu), rdi = rd32(c, 0xecu);
        uint64_t elapsed = 0;
        absolutetime_to_nanoseconds(mach_absolute_time() - start, &elapsed);
        wr32(c, 0x84u, top);
        wr32(c, 0xa4u, rx);
        wr32(c, 0x94u, buf);
        wr32(c, 0xf4u, rdi);
        if (buf & 2u) {
            const uint32_t completedSlot = gWriteSlot & 1u;
            ++done;
            if (elapsed - lastAec >= 200000000ULL) {
                lastAec = elapsed;
                aecStep(completedSlot);
            }
            if (ctrl && done > 2u) {
                __atomic_store_n(&ctrl->latestReadySlot, completedSlot, __ATOMIC_RELEASE);
                __atomic_fetch_add(&ctrl->frameSeq, 1u, __ATOMIC_RELEASE);
            }
            gWriteSlot = completedSlot ^ 1u;
            wr32(gLiveVfe.va, 0x404u, static_cast<uint32_t>((gCamDmaPa + static_cast<uint64_t>(gWriteSlot) * kCamSlotStride) >> 8));
            wr32(c, 0x18u, (1u << 4) | (1u << 20));
        } else if (!(tick % 4u)) {
            wr32(gLiveVfe.va, 0x404u, static_cast<uint32_t>((gCamDmaPa + static_cast<uint64_t>(gWriteSlot & 1u) * kCamSlotStride) >> 8));
            wr32(c, 0x18u, (1u << 4) | (1u << 20));
        }
        wr32(c, 0x14u, 1u);
        if (tick < 4u || elapsed - lastReport >= 500000000ULL) {
            lastReport = elapsed;
            uint32_t w0 = 0, wmid = 0;
            if (gCamDmaUncachedVa) {
                const uint32_t rslot = ctrl ? (__atomic_load_n(&ctrl->latestReadySlot, __ATOMIC_ACQUIRE) & 1u) : 0u;
                const uint8_t *rva = gCamDmaUncachedVa + static_cast<size_t>(rslot) * kCamSlotStride;
                memcpy(&w0, rva, 4u);
                const size_t midOff = static_cast<size_t>(gActiveH / 2u) * static_cast<size_t>(gActiveStride) +
                                      (static_cast<size_t>(gActiveW / 2u) >> 2) * 5u;
                memcpy(&wmid, rva + midOff, 4u);
            }
            snprintf(native_cam_probe_text, sizeof(native_cam_probe_text),
                     "CAM live s=%u done=%u w0=%x wmid=%x nz=%u avg=%u max=%u exp=%x gain=%x",
                     gActiveSensor, done, w0, wmid, gAecNz, gAecAvg, gAecMax, gAecExp, gAecGain);
        }
        ++tick;
        IOSleep(1);
    }
    __atomic_store_n(&gWorkerRunning, 0, __ATOMIC_RELEASE);
    thread_terminate(current_thread());
}

int stopStreamLocked() {
    __atomic_store_n(&gStreamActive, 0, __ATOMIC_RELEASE);
    while (__atomic_load_n(&gWorkerRunning, __ATOMIC_ACQUIRE)) IOSleep(1);
    if (gLiveVfe.va) wr32(gLiveVfe.va, 0x400u, 0u);
    if (gLiveTlmm.va && gActiveSensor < NUWA_CAM_SENSOR_COUNT) {
        gTlmm = gLiveTlmm.va;
        const NuwaCamSensorSpec &s = kNuwaCamSensors[gActiveSensor];
        Bus b = {s.sda_gpio, s.scl_gpio, 0};
        if (gActiveIsS5k) (void)write16_2(b, gActiveSlave, 0x0100u, 0x0000u);
        else (void)write16(b, gActiveSlave, 0x0100u, 0x00u);
        pinOut(s.reset_gpio, false);
        if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
        if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
        if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
        if (gCmdDbCache) (void)voteSensorRails(gCmdDbCache, s, 0);
    }
    gActiveSensor = 0xffffffffu;
    gActiveMode = 0xffffffffu;
    unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
    unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
    IOLog("[nuwa-cam] live stream stopped\n");
    return 0;
}

uint32_t probeOne(const NuwaCamSensorSpec &s, const uint8_t *cmdDb, uintptr_t gcc, uintptr_t camcc) {
    const uint32_t savedMclk = ctlOf(s.mclk_gpio);
    const uint32_t savedRst  = ctlOf(s.reset_gpio);
    const uint32_t savedSda  = ctlOf(s.sda_gpio);
    const uint32_t savedScl  = ctlOf(s.scl_gpio);
    const uint32_t savedAvdd = s.avdd_gpio ? ctlOf(s.avdd_gpio) : 0u;
    const uint32_t savedAv2  = s.avdd2_gpio ? ctlOf(s.avdd2_gpio) : 0u;
    const uint32_t savedOis  = s.ois_vaf_gpio ? ctlOf(s.ois_vaf_gpio) : 0u;

    pinOut(s.reset_gpio, false);
    IOSleep(1);

    int rc = voteSensorRails(cmdDb, s, 1);
    bool railsOk = (rc == 0);
    if (!railsOk) native_cam_probe_stats[6] = rc;
    if (railsOk) {
        if (s.avdd_gpio) pinOut(s.avdd_gpio, true);
        if (s.avdd2_gpio) pinOut(s.avdd2_gpio, true);
        if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, true);
        IOSleep(3);
    }

    const bool clk = railsOk && branchOn(gcc, kGccCamAhb) && branchOn(gcc, kGccCamXo) && branchOn(camcc, kGdscClk);
    bool gdsc = false, mclk = false;
    uint32_t gdscFound = 0;
    if (clk) {
        gdscFound = rd32(camcc, kTitanGdscr);
        wr32(camcc, kTitanGdscr, gdscFound & ~1u);
        gdsc = waitBits(camcc, kTitanGdscr + 4u, 1u << 16, 1u << 16, 100000u);
        if (gdsc) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | (1u << 11));
    }
    const uint32_t cfg = gdsc ? rd32(camcc, s.mclk_rcg + 4u) : 0u;
    if (gdsc) {
        wr32(camcc, s.mclk_rcg + 4u, (cfg & ~0x371fu) | 1u);
        wr32(camcc, s.mclk_rcg, rd32(camcc, s.mclk_rcg) | 1u);
        mclk = waitBits(camcc, s.mclk_rcg, 1u, 0u, 10000u);
        if (mclk) {
            wr32(camcc, s.mclk_cbcr, rd32(camcc, s.mclk_cbcr) | 1u);
            mclk = waitBits(camcc, s.mclk_cbcr, 1u << 31, 0u, 10000u);
        }
        wr32(gTlmm, s.mclk_gpio * 0x1000u, pinCtl(savedMclk, 1u, s.cell_index == 1u ? 4u : 6u, 0u, false));
        IOSleep(4);
        pinOut(s.reset_gpio, true);
        IOSleep(20);
    }

    Bus b = {s.sda_gpio, s.scl_gpio, 0};
    wr32(gTlmm, s.sda_gpio * 0x1000u + 4u, 0u);
    wr32(gTlmm, s.scl_gpio * 0x1000u + 4u, 0u);
    line(s.sda_gpio, true); line(s.scl_gpio, true); IODelay(50);
    const bool busIdle = mclk && i2cIdle(b);
    bool hit = busIdle && i2cAck(b, s.i2c_slave_7bit);
    if (busIdle && !hit && s.i2c_aon_7bit && i2cAck(b, s.i2c_aon_7bit)) {
        (void)(write16(b, s.i2c_aon_7bit, 0x1000u, 0x00u) && write16(b, s.i2c_aon_7bit, 0x1001u, 0x04u));
        IOSleep(5);
        hit = i2cAck(b, s.i2c_slave_7bit);
    }
    uint8_t id[3] = {0, 0, 0};
    const bool idOk = hit && read16(b, s.i2c_slave_7bit, s.id_reg, id, s.id_bytes);
    uint32_t chipId = 0;
    for (unsigned i = 0; i < s.id_bytes; ++i) chipId = (chipId << 8) | id[i];

    char acks[32] = "";
    if (busIdle && !hit) {
        unsigned at = 0;
        for (unsigned a = 0x08u; a <= 0x77u && at + 4 < sizeof(acks); ++a) {
            if ((a < 0x50u || a > 0x5fu) && i2cAck(b, static_cast<uint8_t>(a)))
                at += static_cast<unsigned>(snprintf(acks + at, sizeof(acks) - at, "%s%02x", at ? "," : "", a));
        }
    }
    {
        const size_t cur = strlen(native_cam_probe_text);
        if (cur + 4 < sizeof(native_cam_probe_text)) {
            snprintf(native_cam_probe_text + cur, sizeof(native_cam_probe_text) - cur,
                     " %c:%d%d%d%d%d/%d=%x[%s]",
                     s.name[0], railsOk ? 1 : 0, clk ? 1 : 0, gdsc ? 1 : 0, mclk ? 1 : 0,
                     busIdle ? 1 : 0, hit ? 1 : 0, chipId, acks);
        }
    }

    pinOut(s.reset_gpio, false);
    IOSleep(1);
    if (mclk) wr32(camcc, s.mclk_cbcr, rd32(camcc, s.mclk_cbcr) & ~1u);
    if (gdsc) { wr32(camcc, s.mclk_rcg + 4u, cfg); wr32(camcc, s.mclk_rcg, rd32(camcc, s.mclk_rcg) | 1u); }
    if (gdsc && (gdscFound & 1u)) wr32(camcc, kTitanGdscr, rd32(camcc, kTitanGdscr) | 1u);
    if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
    if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
    if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
    (void)voteSensorRails(cmdDb, s, 0);
    wr32(gTlmm, s.mclk_gpio * 0x1000u, savedMclk);
    wr32(gTlmm, s.reset_gpio * 0x1000u, savedRst);
    wr32(gTlmm, s.sda_gpio * 0x1000u, savedSda);
    wr32(gTlmm, s.scl_gpio * 0x1000u, savedScl);
    if (s.avdd_gpio) wr32(gTlmm, s.avdd_gpio * 0x1000u, savedAvdd);
    if (s.avdd2_gpio) wr32(gTlmm, s.avdd2_gpio * 0x1000u, savedAv2);
    if (s.ois_vaf_gpio) wr32(gTlmm, s.ois_vaf_gpio * 0x1000u, savedOis);

    if (hit) native_cam_probe_stats[1] |= (1 << s.cell_index);
    return idOk ? chipId : 0u;
}

void probeThread(void *, wait_result_t) {
    IOSleep(25000);
    if (__atomic_load_n(&gStreamActive, __ATOMIC_ACQUIRE)) {
        thread_terminate(current_thread());
        return;
    }
    native_cam_probe_stats[0] = 1;
    snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM st=1");

    Region gcc, tlmm, camcc;
    if (!ensureCmdDbCopy() ||
        !mapRegion(kGccWindow, 0x4000u, gcc) || !mapRegion(kTlmmBase, 0x100000u, tlmm) ||
        !mapRegion(kCamCcBase, 0x20000u, camcc)) {
        native_cam_probe_stats[0] = -1;
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM st=-1 map_fail");
    } else {
        StreamGuard guard;
        if (!__atomic_load_n(&gStreamActive, __ATOMIC_ACQUIRE)) {
            gTlmm = tlmm.va;
            const unsigned order[4] = {1u, 0u, 2u, 3u};
            uint32_t ids[4] = {0, 0, 0, 0};
            for (unsigned i = 0; i < 4u; ++i) {
                const unsigned idx = order[i];
                if (nuwa_cam_probe_allowed(1, &kNuwaCamSensors[idx])) {
                    ids[idx] = probeOne(kNuwaCamSensors[idx], gCmdDbCache, gcc.va, camcc.va);
                    native_cam_probe_stats[7] = native_cam_probe_stats[7] + 1;
                }
            }
            native_cam_probe_stats[2] = static_cast<int32_t>(ids[0]);
            native_cam_probe_stats[3] = static_cast<int32_t>(ids[1]);
            native_cam_probe_stats[4] = static_cast<int32_t>(ids[2]);
            native_cam_probe_stats[5] = static_cast<int32_t>(ids[3]);
            native_cam_probe_stats[0] = 2;
            if (native_cam_probe_text[7] == '1') native_cam_probe_text[7] = '2';
        }
    }
    unmapRegion(camcc); unmapRegion(tlmm); unmapRegion(gcc);
    thread_terminate(current_thread());
}
} // namespace

extern "C" void nuwa_cam_sensor_probe(void) {
    unsigned enable = 0, cam = 0;
    PE_parse_boot_argn("nuwa-cam-probe", &enable, sizeof(enable));
    PE_parse_boot_argn("camera", &cam, sizeof(cam));
    if (enable != 1u && cam != 1u) return;
    if (!gStreamLock) gStreamLock = IOLockAlloc();
    // Pre-allocate the 24 MiB contiguous DMA buffer at boot before RAM fragments.
    if (cam == 1u) (void)ensureCamDmaReady();
    if (enable == 1u) {
        thread_t th = nullptr;
        if (kernel_thread_start(probeThread, nullptr, &th) == KERN_SUCCESS) thread_deallocate(th);
    }
}

extern "C" IOBufferMemoryDescriptor *nuwa_cam_get_dma_buf(void) {
    return gCamDmaBuf;
}

extern "C" int nuwa_cam_stream_stop(void) {
    if (!gStreamLock) return 0;
    StreamGuard guard;
    return gStreamActive ? stopStreamLocked() : 0;
}

extern "C" int nuwa_cam_stream_start(uint32_t sensorId, uint32_t modeId,
                                     uint32_t *outW, uint32_t *outH, uint32_t *outStride) {
    if (!gStreamLock) gStreamLock = IOLockAlloc();
    if (!gStreamLock) return -1;
    StreamGuard guard;
    // Phase 4: Front OV32C (1), Rear Tele S5KJN1 (3, default for sensorId=0), Rear Ultra S5KJN1 (2).
    if (sensorId > 3u) {
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM skip s=%u", sensorId);
        return -4;
    }
    const uint32_t hwIdx = (sensorId == 0u) ? 3u : sensorId;
    const bool isS5k = (hwIdx == 2u || hwIdx == 3u);
    const uint32_t w = isS5k ? 4080u : 3264u;
    const uint32_t h = isS5k ? 2296u : 1836u;
    const uint32_t stride = isS5k ? 5104u : 4080u; // S5KJN1 ALIGN(4080*10/8, 16) = 5104
    if (outW) *outW = w;
    if (outH) *outH = h;
    if (outStride) *outStride = stride;

    if (gStreamActive && gActiveSensor == hwIdx && gActiveMode == modeId) return 0;
    if (gStreamActive) stopStreamLocked();

    snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM starting s=%u hw=%u", sensorId, hwIdx);
    if (!ensureCmdDbCopy() || !ensureCamDmaReady()) {
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-5 dma_smmu s=%u", hwIdx);
        return -5;
    }

    const uint32_t phyId = kPhyIdx[hwIdx]; // front=4, tele=3, ultra=5
    const uint64_t phyPa = 0x0ace4000ULL + static_cast<uint64_t>(phyId) * 0x2000ULL;
    if (!mapRegion(kGccWindow, 0x4000u, gLiveGcc) || !mapRegion(kTlmmBase, 0x100000u, gLiveTlmm) ||
        !mapRegion(kCamCcBase, 0x20000u, gLiveCamcc) || !mapRegion(phyPa, 0x2000u, gLivePhy) ||
        !mapRegion(0x0acca000ULL, 0x2000u, gLiveCsid) || !mapRegion(0x0accb000ULL, 0x1800u, gLiveVfe)) {
        unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
        unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-2 map s=%u", hwIdx);
        return -2;
    }
    gTlmm = gLiveTlmm.va;
    const NuwaCamSensorSpec &s = kNuwaCamSensors[hwIdx];
    pinOut(s.reset_gpio, false);
    IOSleep(1);
    if (voteSensorRails(gCmdDbCache, s, 1) != 0) {
        unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
        unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-6 rail s=%u", hwIdx);
        return -6;
    }
    // Enable external analog/VAF/OIS LDO GPIOs (wide: 69/66/6, ultra: 91, tele: 57)
    if (s.avdd_gpio) pinOut(s.avdd_gpio, true);
    if (s.avdd2_gpio) pinOut(s.avdd2_gpio, true);
    if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, true);
    // Shared CSIPHY analog rails (verified in nuwa base_03.dts: ldoe1=880mV, ldoe3=1200mV; NEVER turned off).
    (void)voteCamRail(gCmdDbCache, "ldoe1", 880u, kModeHpm, 1);
    (void)voteCamRail(gCmdDbCache, "ldoe3", 1200u, kModeHpm, 1);
    IOSleep(3);

    (void)branchOn(gLiveGcc.va, kGccCamAhb);
    (void)branchOn(gLiveGcc.va, kGccCamXo);
    (void)branchOn(gLiveGcc.va, 0x2010u);
    (void)branchOn(gLiveCamcc.va, kGdscClk);
    wr32(gLiveCamcc.va, kTitanGdscr, rd32(gLiveCamcc.va, kTitanGdscr) & ~1u);
    if (!waitBits(gLiveCamcc.va, kTitanGdscr + 4u, 1u << 16, 1u << 16, 100000u)) {
        if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
        if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
        if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
        pinOut(s.reset_gpio, false);
        (void)voteSensorRails(gCmdDbCache, s, 0);
        unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
        unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-8 gdsc s=%u", hwIdx);
        return -8;
    }
    wr32(gLiveCamcc.va, kTitanGdscr, rd32(gLiveCamcc.va, kTitanGdscr) | (1u << 11));
    const uint32_t cfg = rd32(gLiveCamcc.va, s.mclk_rcg + 4u);
    wr32(gLiveCamcc.va, s.mclk_rcg + 4u, (cfg & ~0x371fu) | 1u);
    wr32(gLiveCamcc.va, s.mclk_rcg, rd32(gLiveCamcc.va, s.mclk_rcg) | 1u);
    if (!waitBits(gLiveCamcc.va, s.mclk_rcg, 1u, 0u, 10000u)) {
        if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
        if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
        if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
        pinOut(s.reset_gpio, false);
        (void)voteSensorRails(gCmdDbCache, s, 0);
        unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
        unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
        snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-9 mclk s=%u", hwIdx);
        return -9;
    }
    wr32(gLiveCamcc.va, s.mclk_cbcr, rd32(gLiveCamcc.va, s.mclk_cbcr) | 1u);
    wr32(gTlmm, s.mclk_gpio * 0x1000u, pinCtl(ctlOf(s.mclk_gpio), 1u, hwIdx == 1u ? 4u : 6u, 0u, false));
    IOSleep(4);
    pinOut(s.reset_gpio, true);
    IOSleep(20);

    Bus b = {s.sda_gpio, s.scl_gpio, 0};
    wr32(gTlmm, s.sda_gpio * 0x1000u + 4u, 0u);
    wr32(gTlmm, s.scl_gpio * 0x1000u + 4u, 0u);
    line(s.sda_gpio, true); line(s.scl_gpio, true); IODelay(50);
    uint8_t slave = s.i2c_slave_7bit;
    if (s.i2c_aon_7bit && !i2cAck(b, slave) && i2cAck(b, s.i2c_aon_7bit)) {
        (void)write16(b, s.i2c_aon_7bit, 0x1000u, 0x00u);
        (void)write16(b, s.i2c_aon_7bit, 0x1001u, 0x04u);
        IOSleep(5);
    }
    if (isS5k && !i2cAck(b, slave)) {
        if (i2cAck(b, 0x2du)) {
            slave = 0x2du;
        } else {
            IOLog("[nuwa-cam] %s no I2C ack at 0x10/0x2d\n", s.name);
            if (s.ois_vaf_gpio) pinOut(s.ois_vaf_gpio, false);
            if (s.avdd2_gpio) pinOut(s.avdd2_gpio, false);
            if (s.avdd_gpio) pinOut(s.avdd_gpio, false);
            pinOut(s.reset_gpio, false);
            (void)voteSensorRails(gCmdDbCache, s, 0);
            unmapRegion(gLiveVfe); unmapRegion(gLiveCsid); unmapRegion(gLivePhy);
            unmapRegion(gLiveCamcc); unmapRegion(gLiveTlmm); unmapRegion(gLiveGcc);
            snprintf(native_cam_probe_text, sizeof(native_cam_probe_text), "CAM err=-7 nack s=%u", hwIdx);
            return -7;
        }
    }

    const bool pllOk = enableCamPll0(gLiveCamcc.va);
    setRcgCfg(gLiveCamcc.va, 0x10148u, 0u);
    setRcgCfg(gLiveCamcc.va, 0x13de0u, pllOk ? 0x105u : 0u); // camnoc_axi 400 MHz
    // CSI0..3 timer uses PLL0_EVEN/1.5 (src=2, hid=2 -> 0x202); CSI4/5 uses PLL0_ODD/1 (src=3, hid=1 -> 0x301)
    setRcgCfg(gLiveCamcc.va, kPhyTimerRcg[phyId], pllOk ? ((phyId >= 4u) ? 0x301u : 0x202u) : 0u);
    setRcgCfg(gLiveCamcc.va, 0x11290u, pllOk ? 0x105u : 0u);
    setRcgCfg(gLiveCamcc.va, 0x1313cu, pllOk ? 0x105u : 0u);
    setRcgCfg(gLiveCamcc.va, 0x13000u, pllOk ? 0x105u : 0u);
    branchOn(gLiveCamcc.va, 0x13f0cu);
    branchOn(gLiveCamcc.va, 0x13c90u);
    branchOn(gLiveCamcc.va, kPhyTimerCbcr[phyId]);
    branchOn(gLiveCamcc.va, kPhyClkCbcr[phyId]);
    branchOn(gLiveCamcc.va, 0x13278u);
    branchOn(gLiveCamcc.va, 0x13274u);
    branchOn(gLiveCamcc.va, 0x13268u);
    branchOn(gLiveCamcc.va, 0x1312cu);
    branchOn(gLiveCamcc.va, 0x13138u);

    wr32(gLivePhy.va, 0x1014u, 0xd5u);
    wr32(gLivePhy.va, 0x1018u, 0x01u);
    wr32(gLivePhy.va, 0x101cu, 0x02u);
    wr32(gLivePhy.va, 0x1000u, 0x00u);
    const uint8_t settleCnt = isS5k
        ? (pllOk ? nuwa_cam_csiphy_settle_cnt(857600000ULL, 400000000ULL) : 0x03u)
        : (pllOk ? 0x0eu : 0x03u);
    for (const PhyReg &r : kCsiphySm8550) {
        uint8_t v = r.val;
        if (r.flag == 1) v = settleCnt;
        else if (r.flag == 2) v = 0x00u;
        wr32(gLivePhy.va, r.reg, v);
    }
    gWriteSlot = 0u;
    gActiveSensor = hwIdx;
    gActiveSlave = slave;
    gActiveIsS5k = isS5k;
    gActiveMode = modeId;
    gActiveW = w;
    gActiveH = h;
    gActiveStride = stride;
    gAecAvg = 0u;
    gAecMax = 0u;

    configureWriter(phyId, false, stride, h);

    if (gCamDmaUncachedVa) {
        memset(gCamDmaUncachedVa, 0x5A, 4096);
        memset(gCamDmaUncachedVa + kCamSlotStride, 0x5A, 4096);
        auto *ctrl = reinterpret_cast<NuwaCamDmaCtrl *>(gCamDmaUncachedVa + kCamCtrlOffset);
        ctrl->magic = kCamCtrlMagic;
        ctrl->latestReadySlot = 0u;
        ctrl->frameSeq = 0u;
        ctrl->bayerOrder = isS5k ? 1u : 0u;
        ctrl->sensorId = hwIdx;
        ctrl->generation = ++gStreamGen;
        ctrl->width = w;
        ctrl->height = h;
        ctrl->stride = stride;
        __asm__ volatile("dsb sy" ::: "memory");
    }

    unsigned wrOk = 0;
    if (isS5k) {
        /* #16: S5KJN1 requires soft reset (0x6010=1) + OTP/clock release (0x6226=1)
         * and 8-bit MODE_SELECT (0x0100=0x01), matching pubglite55 QcomCamSensor.c. */
        (void)write16_2(b, slave, 0x6028u, 0x4000u);
        (void)write16_2(b, slave, 0x6010u, 0x0001u);
        IOSleep(6);
        (void)write16_2(b, slave, 0x6226u, 0x0001u);
        IOSleep(11);
        wrOk += applyS5kRegs(b, slave, kS5kjn1InitRegs, sizeof(kS5kjn1InitRegs) / sizeof(kS5kjn1InitRegs[0]));
        wrOk += applyS5kRegs(b, slave, kS5kjn1Mode4080x2296Regs, sizeof(kS5kjn1Mode4080x2296Regs) / sizeof(kS5kjn1Mode4080x2296Regs[0]));
        nuwa_cam_aec_init_s5kjn1(&gAecState);
        gAecExp = gAecState.exposure_lines;
        gAecGain = gAecState.gain_reg;
        /* #16: Write initial exposure/gain BEFORE stream-on so frame 1 is never dark/uninitialized. */
        (void)write16_2(b, slave, 0x0202u, static_cast<uint16_t>(gAecExp));
        (void)write16_2(b, slave, 0x0204u, static_cast<uint16_t>(gAecGain));
        (void)write16(b, slave, 0x0100u, 0x01u);
    } else {
        wrOk += applyRegs(b, slave, kOv32cInit, sizeof(kOv32cInit) / sizeof(CamReg16));
        wrOk += applyRegs(b, slave, kOv32cMode2, sizeof(kOv32cMode2) / sizeof(CamReg16));
        gAecExp = 0x0520u;
        gAecGain = 0x0200u; /* 2x initial analog gain for reliable indoor non-black first frames */
        (void)write16(b, slave, 0x3208u, 0x00u);
        (void)write16(b, slave, 0x3500u, 0x00u);
        (void)write16(b, slave, 0x3501u, static_cast<uint8_t>((gAecExp >> 8) & 0xffu));
        (void)write16(b, slave, 0x3502u, static_cast<uint8_t>(gAecExp & 0xffu));
        (void)write16(b, slave, 0x3508u, static_cast<uint8_t>((gAecGain >> 8) & 0x1fu));
        (void)write16(b, slave, 0x3509u, static_cast<uint8_t>(gAecGain & 0xffu));
        (void)write16(b, slave, 0x3208u, 0x10u);
        (void)write16(b, slave, 0x3208u, 0xa0u);
        (void)write16(b, slave, 0x0100u, 0x01u);
    }
    __atomic_store_n(&gStreamActive, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&gWorkerRunning, 1, __ATOMIC_RELEASE);
    thread_t th = nullptr;
    if (kernel_thread_start(liveStreamLoop, nullptr, &th) != KERN_SUCCESS) {
        __atomic_store_n(&gWorkerRunning, 0, __ATOMIC_RELEASE);
        stopStreamLocked();
        return -3;
    }
    thread_deallocate(th);
    IOLog("[nuwa-cam] live %s started hw=%u phy=%u slave=0x%x wr=%u rx=0x%x rdi0=0x%x pa=0x%llx\n",
          s.name, hwIdx, phyId, slave, wrOk, rd32(gLiveCsid.va, 0x9cu), rd32(gLiveCsid.va, 0xecu), gCamDmaPa);
    return 0;
}

extern "C" void nuwa_cam_imx989_probe_text(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    const NuwaCamSensorSpec &w = kNuwaCamSensors[0];
    snprintf(buf, cap,
             "CAM_PROBE model=%s phy=%u sda=%u scl=%u mclk=%u rst=%u slave=0x%x idreg=0x%04x active=%u nz=%u avg=%u max=%u exp=%x gain=%x txt=[%s]",
             w.sensor_model, w.csiphy_index, w.sda_gpio, w.scl_gpio, w.mclk_gpio, w.reset_gpio,
             w.i2c_slave_7bit, w.id_reg, gActiveSensor, gAecNz, gAecAvg, gAecMax, gAecExp, gAecGain,
             native_cam_probe_text);
}

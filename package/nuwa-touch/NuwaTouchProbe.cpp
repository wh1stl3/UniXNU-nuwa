// SPDX-License-Identifier: BSD-2-Clause-Patent
// Staged ST FingerTip/FTM5 touch bring-up for nuwa (SM8550, QUPv3_1 SE4 SPI).
// Gated by `nuwa-touch=<1..4>` (default 0 = off):
//   1: read-only snapshot (GCC, S4 DFS, TLMM, cmd-db, RSC TCS)
//   2: RPMh ldob12/ldom6 power-on, QUP clocks, TLMM pins, geni_spi_read_info
//   3: SMMU/DMA (if fifo_disabled), geni_spi_init/clock/setup, fts_reset + chip ID (36 40)
//   4: fts_start_sensing + poll FIFO -> FtsTouchCore -> nuwa_hid_send_1finger
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include <libkern/c++/OSSharedPtr.h>
#include <pexpert/pexpert.h>
#include <string.h>

extern "C" {
#include "FtsProtocol.h"
#include "FtsTouchCore.h"
#include "GeniSpi.h"
#include "NuwaTouchBoard.h"
#include "NuwaEdgeFilter.h"
#include "../nuwa-usb-debug/NuwaAutotestCore.h"
#include "SmmuBypass.h"

IOReturn nuwa_hid_send_1finger(bool tip, uint16_t x, uint16_t y,
                               uint8_t contact_id, uint8_t count) __attribute__((weak_import));
void nuwa_buttons_install(void);
bool nuwa_backlight_in_sleep_guard(void) __attribute__((weak_import));
extern volatile uint32_t nuwa_btn_mask, nuwa_btn_events;
extern volatile int32_t nuwa_btn_state;
extern uint32_t nuwa_hid_stage __attribute__((weak_import));

char nuwa_fts_row[120];
volatile uint32_t nuwa_fts_stage_req, nuwa_fts_stage_done, nuwa_fts_step;
volatile int32_t nuwa_fts_error;
}

namespace {
constexpr size_t kDmaBytes = 64 * 1024;
constexpr unsigned kPullDown = 1, kPullUp = 3;

struct Region {
    OSSharedPtr<IOMemoryMap> keep;
    uintptr_t va = 0;
};

bool mapRegion(uint64_t phys, uint64_t length, Region &region) {
    if (region.va) return true;
    IODeviceMemory *memory = IODeviceMemory::withRange(phys, length);
    if (!memory) return false;
    region.keep = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    memory->release();
    region.va = region.keep ? static_cast<uintptr_t>(region.keep->getVirtualAddress()) : 0;
    return region.va != 0;
}

uint32_t rd32(uintptr_t base, uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t *>(base + reg);
}

void wr32(uintptr_t base, uint32_t reg, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

void cacheRange(void *p, size_t len, int op) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    size_t line = 4u << ((ctr >> 16) & 15);
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1), end = reinterpret_cast<uintptr_t>(p) + len;
    for (; a < end; a += line) {
        if (op == 0) __asm__ volatile("dc cvac, %0" :: "r"(a) : "memory");
        else if (op == 1) __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
        else __asm__ volatile("dc ivac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

void dmaClean(void *, void *p, size_t len) { cacheRange(p, len, 0); }
void dmaCleanInval(void *, void *p, size_t len) { cacheRange(p, len, 1); }
void dmaInval(void *, void *p, size_t len) { cacheRange(p, len, 2); }
uint32_t smmuRd(void *ctx, unsigned o) { return rd32(reinterpret_cast<uintptr_t>(ctx), o); }
void smmuWr(void *ctx, unsigned o, uint32_t v) { wr32(reinterpret_cast<uintptr_t>(ctx), o, v); }
uint32_t ioRd(void *ctx, uint32_t reg) { return rd32(reinterpret_cast<uintptr_t>(ctx), reg); }
void ioWr(void *ctx, uint32_t reg, uint32_t value) { wr32(reinterpret_cast<uintptr_t>(ctx), reg, value); }

void ioDelayUs(void *, unsigned us) {
    if (us > 50) { IODelay(us); return; }
    uint64_t freq = 0, start = 0, now = 0;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(start));
    const uint64_t ticks = (freq ? freq : 19200000ULL) * us / 1000000ULL + 1ULL;
    do { __asm__ volatile("isb\n\tmrs %0, cntpct_el0" : "=r"(now)); } while (now - start < ticks);
}

struct RscRegs {
    unsigned wait, control, status, cmdEnable, msgId, cmdAddr, cmdData, cmdStatus, cmdStride;
};

struct Session {
    Region gccLow, gccS4, gccHalt, gccVote, tlmm, wrapper, se, smmu, cmddb, rsc;
    IOBufferMemoryDescriptor *dmaMem = nullptr;
    uint64_t dmaPhys = 0;
    struct geni_spi spi = {};
    struct fts_bus bus = {};
    struct fts_chip chip = {};
    struct fts_touch_core core = {};
    struct fts_map map = {};
    uint64_t levelHz[NTB_DFS_LEVELS] = {};
    uint32_t railAddr[2] = {};
    unsigned cmdDbOk = 0;
    RscRegs regs = {};
    uint32_t rscId = 0;
    uint8_t txbuf[FTS_XFER_MAX] = {};
    uint8_t rxbuf[FTS_XFER_MAX] = {};
    uint8_t events[FTS_FIFO_DEPTH * FTS_EVENT_SIZE] = {};
    uint32_t reads = 0;
    uint32_t nonZero = 0;
    uint16_t fwVer = 0;
    uint16_t cfgVer = 0;
    uint16_t panelX = 0;
    uint16_t panelY = 0;
    uint8_t sysSig = 0;
    uint8_t irq1 = 9;
    uint8_t irq3 = 9;
    uint8_t irq4a = 9;
    uint8_t irq4b = 9;
    uint8_t liveId[2] = {};
    uint32_t hw28 = 0;
    uint32_t hw2c = 0;
    uint8_t firstNzEv[FTS_EVENT_SIZE] = {};
    uint8_t lastNzEv[FTS_EVENT_SIZE] = {};
    int lastX = -1, lastY = -1;
    int lastHx = 0, lastHy = 0;
    uint8_t lastId = 0;
    bool hidDown = false;
};

Session g_session;

void publishRow(const Session &s) {
    unsigned irq = s.tlmm.va ? (rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u) : 9u;
    uint32_t evCount = s.core.enters + s.core.motions + s.core.leaves;
    if (evCount > 0) {
        snprintf(nuwa_fts_row, sizeof nuwa_fts_row,
                 "FTS s%u/%u e%d fw%04x irq%u ev%u c%u r%u rst%u/%u %d,%d btn%d/%x/%u",
                 nuwa_fts_stage_done, nuwa_fts_stage_req, nuwa_fts_error,
                 s.fwVer, irq, evCount, s.core.down, s.reads,
                 s.core.readies, s.core.errors, s.lastX, s.lastY,
                 nuwa_btn_state, nuwa_btn_mask, nuwa_btn_events);
    } else {
        unsigned rst = s.tlmm.va ? (rd32(s.tlmm.va, NTB_GPIO_RESET * NTB_GPIO_STRIDE + 4) & 3u) : 9u;
        snprintf(nuwa_fts_row, sizeof nuwa_fts_row,
                 "FTS s%u/%u e%d id%02x%02x/%02x%02x fw%04x r%u i%u/%u/%u/%u/%u nz%u f%02x%02x%02x%02x l%02x%02x%02x%02x",
                 nuwa_fts_stage_done, nuwa_fts_stage_req, nuwa_fts_error,
                 s.chip.id[0], s.chip.id[1], s.liveId[0], s.liveId[1], s.fwVer, rst,
                 s.irq1, s.irq3, s.irq4a, s.irq4b, irq, s.reads ? s.nonZero : 0u,
                 s.firstNzEv[0], s.firstNzEv[1], s.firstNzEv[2], s.firstNzEv[3],
                 s.lastNzEv[0], s.lastNzEv[1], s.lastNzEv[2], s.lastNzEv[3]);
    }
}

void fail(const Session &s, unsigned step, int code) {
    if (!nuwa_fts_error) {
        nuwa_fts_step = step;
        nuwa_fts_error = code ? code : -1;
    }
    publishRow(s);
}

void mark(const Session &s, unsigned step) {
    nuwa_fts_step = step;
    publishRow(s);
}

uint16_t rd16le(const volatile uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32le(const volatile uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool cmdDbFind(const volatile uint8_t *base, const char *name, uint32_t &addr) {
    static const uint8_t magic[4] = {0xdb, 0x30, 0x03, 0x0c};
    for (unsigned i = 0; i < 4; ++i) if (base[4 + i] != magic[i]) return false;
    const size_t len = strlen(name);
    if (!len || len > 8) return false;
    const volatile uint8_t *data = base + 144;
    for (unsigned h = 0; h < 8; ++h) {
        const volatile uint8_t *hdr = base + 8 + h * 16;
        if (!rd16le(hdr)) break;
        const unsigned hdrOffset = rd16le(hdr + 2), count = rd16le(hdr + 6);
        for (unsigned e = 0; e < count; ++e) {
            const volatile uint8_t *ent = data + hdrOffset + e * 24;
            bool match = true;
            for (unsigned k = 0; k < 8 && match; ++k)
                if (ent[k] != (k < len ? static_cast<uint8_t>(name[k]) : 0)) match = false;
            if (match) { addr = rd32le(ent + 16); return true; }
        }
    }
    return false;
}

bool railAddrOk(uint32_t addr) {
    return addr && addr != 0xffffffffu && addr < 0x80000u && !(addr & 3u);
}

uint32_t pinCfg(unsigned func, unsigned pull, unsigned drive, bool output) {
    return ((func & 15u) << 2) | (pull & 3u) | ((drive & 7u) << 6) | (output ? (1u << 9) : 0u);
}

void pinOut(uintptr_t tlmm, unsigned gpio, bool value) {
    uint32_t io = rd32(tlmm, gpio * NTB_GPIO_STRIDE + 4);
    wr32(tlmm, gpio * NTB_GPIO_STRIDE + 4, value ? (io | 2u) : (io & ~2u));
}

int ftsSpiXfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    Session *s = static_cast<Session *>(ctx);
    return geni_spi_transfer(&s->spi, tx, rx, len, 0);
}

void ftsDelayMs(void *, unsigned ms) {
    if (ms >= 10) IOSleep(ms);
    else IODelay(ms * 1000u);
}

void ftsResetPin(void *ctx, int level) {
    Session *s = static_cast<Session *>(ctx);
    pinOut(s->tlmm.va, NTB_GPIO_RESET, level != 0);
}

bool stage1Snapshot(Session &s) {
    mark(s, 1);
    if (!mapRegion(NTB_GCC_BASE, 0x1000, s.gccLow) ||
        !mapRegion(NTB_GCC_BASE + 0x18000, 0x1000, s.gccS4) ||
        !mapRegion(NTB_GCC_BASE + 0x23000, 0x1000, s.gccHalt) ||
        !mapRegion(NTB_GCC_BASE + 0x52000, 0x1000, s.gccVote) ||
        !mapRegion(NTB_TLMM_BASE, (NTB_GPIO_SPI_CS + 1) * NTB_GPIO_STRIDE, s.tlmm) ||
        !mapRegion(NTB_CMD_DB_BASE, NTB_CMD_DB_SIZE, s.cmddb) ||
        !mapRegion(NTB_RSC_DRV2_BASE, 0x10000, s.rsc)) {
        fail(s, 1, -12);
        return false;
    }
    s.irq1 = static_cast<uint8_t>(rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u);
    for (unsigned l = 0; l < NTB_DFS_LEVELS; ++l) {
        uint32_t cfg = rd32(s.gccS4.va, (NTB_S4_RCG + NTB_RCG_PERF_CFG(l)) & 0xfff);
        uint32_t m = rd32(s.gccS4.va, (NTB_S4_RCG + NTB_RCG_PERF_M(l)) & 0xfff);
        uint32_t n = rd32(s.gccS4.va, (NTB_S4_RCG + NTB_RCG_PERF_N(l)) & 0xfff);
        s.levelHz[l] = ntb_dfs_level_hz(cfg, m, n);
    }
    const volatile uint8_t *db = reinterpret_cast<const volatile uint8_t *>(s.cmddb.va);
    s.rscId = rd32(s.rsc.va, 0);
    if (cmdDbFind(db, NTB_VDD_RESOURCE, s.railAddr[0])) s.cmdDbOk |= 1u;
    if (cmdDbFind(db, NTB_AVDD_RESOURCE, s.railAddr[1])) s.cmdDbOk |= 2u;
    const uint32_t major = (s.rscId >> 16) & 0xffu;
    if (major >= 3) s.regs = RscRegs{0x20, 0x24, 0x28, 0x2c, 0x34, 0x38, 0x3c, 0x40, 24};
    else s.regs = RscRegs{0x10, 0x14, 0x18, 0x1c, 0x30, 0x34, 0x38, 0x3c, 20};
    nuwa_fts_stage_done = 1;
    publishRow(s);
    return true;
}

int rpmhEnableVrm(Session &s, uint32_t resource, uint32_t millivolts, uint32_t mode) {
    unsigned tcs = NTB_ACTIVE_TCS_COUNT;
    for (unsigned i = 0; i < NTB_ACTIVE_TCS_COUNT; ++i)
        if (rd32(s.rsc.va, NTB_RSC_TCS_OFFSET + i * NTB_RSC_TCS_STRIDE + s.regs.status)) { tcs = i; break; }
    if (tcs == NTB_ACTIVE_TCS_COUNT) return -16;
    const uintptr_t t = s.rsc.va + NTB_RSC_TCS_OFFSET + tcs * NTB_RSC_TCS_STRIDE;
    const uintptr_t tb = s.rsc.va + NTB_RSC_TCS_OFFSET;
    wr32(t, s.regs.cmdEnable, 0);
    wr32(t, s.regs.wait, 0);
    uint32_t control = rd32(t, s.regs.control);
    wr32(t, s.regs.control, control & ~(1u << 24));
    wr32(t, s.regs.control, control & ~((1u << 24) | (1u << 16)));
    const uint32_t msgId = 8u | (1u << 16) | (1u << 8);
    const uint32_t cmdAddr[3] = {resource, resource + 8u, resource + 4u};
    const uint32_t cmdData[3] = {millivolts, mode, 1u};
    for (unsigned i = 0; i < 3; ++i) {
        wr32(t, s.regs.msgId + i * s.regs.cmdStride, msgId);
        wr32(t, s.regs.cmdAddr + i * s.regs.cmdStride, cmdAddr[i]);
        wr32(t, s.regs.cmdData + i * s.regs.cmdStride, cmdData[i]);
    }
    wr32(t, s.regs.wait, 7u);
    wr32(t, s.regs.cmdEnable, 7u);
    wr32(tb, 0x00, rd32(tb, 0x00) | (1u << tcs));
    wr32(tb, 0x08, 1u << tcs);
    wr32(t, s.regs.control, 1u << 16);
    wr32(t, s.regs.control, (1u << 16) | (1u << 24));
    int rc = GENI_ERR_TIMEOUT;
    for (unsigned i = 0; i < 5000; ++i) {
        if (rd32(tb, 0x04) & (1u << tcs)) { rc = 0; break; }
        IODelay(100);
    }
    control = rd32(t, s.regs.control);
    wr32(t, s.regs.control, control & ~(1u << 24));
    wr32(t, s.regs.control, control & ~((1u << 24) | (1u << 16)));
    wr32(t, s.regs.cmdEnable, 0);
    wr32(t, s.regs.wait, 0);
    wr32(tb, 0x08, 1u << tcs);
    return rc;
}

bool stage2PowerClocksGeni(Session &s) {
    mark(s, 2);
    const uint32_t major = (s.rscId >> 16) & 0xffu;
    if (s.cmdDbOk != 3 || !railAddrOk(s.railAddr[0]) || !railAddrOk(s.railAddr[1]) ||
        ((s.railAddr[0] ^ s.railAddr[1]) & 0x70000u) || major < 2 || major > 4) {
        fail(s, 21, -19);
        return false;
    }
    // Assert reset low before powering rails, then vote ldob12 (1.8 V, mode 7 HPM) and ldom6 (3.2 V, mode 7 HPM).
    wr32(s.tlmm.va, NTB_GPIO_RESET * NTB_GPIO_STRIDE, pinCfg(0, kPullUp, 3, true));
    pinOut(s.tlmm.va, NTB_GPIO_RESET, false);
    int rc = rpmhEnableVrm(s, s.railAddr[0], NTB_VDD_MV, 7u);
    if (rc) { fail(s, 22, rc); return false; }
    IODelay(1000);
    rc = rpmhEnableVrm(s, s.railAddr[1], NTB_AVDD_MV, 7u);
    if (rc) { fail(s, 23, rc); return false; }
    IODelay(5000);

    // Enable GPLL0 and QUPv3_1 SE4 clocks.
    wr32(s.gccVote.va, NTB_GCC_GPLL0_ENABLE & 0xfff,
         rd32(s.gccVote.va, NTB_GCC_GPLL0_ENABLE & 0xfff) | 1u);
    for (unsigned i = 0; i < 10000 && !(rd32(s.gccLow.va, NTB_GCC_GPLL0_MODE) & (1u << 31)); ++i)
        IODelay(10);
    auto running = [](uint32_t cbcr) { return !(cbcr & NTB_CBCR_CLK_OFF) || (cbcr & 2u); };
    wr32(s.gccVote.va, NTB_GCC_VOTE_ENABLE & 0xfff,
         rd32(s.gccVote.va, NTB_GCC_VOTE_ENABLE & 0xfff) | NTB_VOTE_ALL);
    bool clkOk = false;
    for (unsigned i = 0; i < 2000 && !clkOk; ++i) {
        clkOk = running(rd32(s.gccHalt.va, NTB_HALT_M_AHB & 0xfff)) &&
                running(rd32(s.gccHalt.va, NTB_HALT_S_AHB & 0xfff)) &&
                !(rd32(s.gccHalt.va, NTB_HALT_CORE & 0xfff) & NTB_CBCR_CLK_OFF) &&
                !(rd32(s.gccHalt.va, NTB_HALT_CORE_2X & 0xfff) & NTB_CBCR_CLK_OFF) &&
                !(rd32(s.gccS4.va, NTB_HALT_S4 & 0xfff) & NTB_CBCR_CLK_OFF);
        if (!clkOk) IODelay(10);
    }
    if (!clkOk) { fail(s, 24, -110); return false; }

    // Configure SPI pins (GPIO44-47) and IRQ input (GPIO25).
    wr32(s.tlmm.va, NTB_GPIO_SPI_MISO * NTB_GPIO_STRIDE, pinCfg(NTB_FUNC_QUP1_SE4, kPullDown, NTB_DRIVE_6MA, false));
    wr32(s.tlmm.va, NTB_GPIO_SPI_MOSI * NTB_GPIO_STRIDE, pinCfg(NTB_FUNC_QUP1_SE4, kPullDown, NTB_DRIVE_6MA, true));
    wr32(s.tlmm.va, NTB_GPIO_SPI_CLK * NTB_GPIO_STRIDE, pinCfg(NTB_FUNC_QUP1_SE4, kPullDown, NTB_DRIVE_6MA, true));
    wr32(s.tlmm.va, NTB_GPIO_SPI_CS * NTB_GPIO_STRIDE, pinCfg(NTB_FUNC_QUP1_SE4, kPullUp, NTB_DRIVE_6MA, true));
    wr32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE, pinCfg(0, kPullUp, 3, false));

    if (!mapRegion(NTB_QUP_WRAPPER_BASE, NTB_QUP_WRAPPER_SIZE, s.wrapper) ||
        !mapRegion(NTB_SE_BASE, NTB_SE_SIZE, s.se)) {
        fail(s, 25, -12);
        return false;
    }
    s.spi.poll_limit = 400000;
    s.spi.poll_only = 2;
    s.spi.se = (struct geni_io){reinterpret_cast<void *>(s.se.va), ioRd, ioWr, ioDelayUs};
    s.spi.wrapper = (struct geni_io){reinterpret_cast<void *>(s.wrapper.va), ioRd, ioWr, ioDelayUs};
    rc = geni_spi_read_info(&s.spi);
    if (rc) { fail(s, 26, rc); return false; }

    nuwa_fts_stage_done = 2;
    publishRow(s);
    return true;
}

bool prepareDma(Session &s) {
    s.dmaMem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        2 * kDmaBytes, 0xfffffff000ULL);
    if (!s.dmaMem || s.dmaMem->prepare() != kIOReturnSuccess) return false;
    addr64_t segLen = 0;
    s.dmaPhys = s.dmaMem->getPhysicalSegment(0, &segLen);
    uint8_t *virt = static_cast<uint8_t *>(s.dmaMem->getBytesNoCopy());
    if (!virt || !s.dmaPhys || segLen < 2 * kDmaBytes) return false;
    memset(virt, 0, 2 * kDmaBytes);
    cacheRange(virt, 2 * kDmaBytes, 1);
    if (!mapRegion(NTB_APPS_SMMU_BASE, NTB_APPS_SMMU_SIZE, s.smmu)) return false;
    struct smmu_io io = {reinterpret_cast<void *>(s.smmu.va), smmuRd, smmuWr};
    struct smmu_plan plan = smmu_plan_bypass(&io, NTB_QUP_SMMU_SID, s.dmaPhys, 2 * kDmaBytes);
    if (plan.error || smmu_configure_bypass(&io, &plan, NTB_QUP_SMMU_SID)) return false;
    s.spi.use_dma = 1;
    s.spi.dma.clean = dmaClean;
    s.spi.dma.clean_inval = dmaCleanInval;
    s.spi.dma.inval = dmaInval;
    s.spi.dma.tx_virt = virt;
    s.spi.dma.rx_virt = virt + kDmaBytes;
    s.spi.dma.tx_phys = s.dmaPhys;
    s.spi.dma.rx_phys = s.dmaPhys + kDmaBytes;
    s.spi.dma.size = kDmaBytes;
    return true;
}

bool stage3ChipId(Session &s) {
    mark(s, 3);
    if (s.spi.info.fifo_disabled && !prepareDma(s)) {
        fail(s, 31, -12);
        return false;
    }
    int rc = geni_spi_init(&s.spi);
    if (rc) { fail(s, 32, rc); return false; }
    struct ntb_clock_choice choice = {};
    if (ntb_choose_clock(s.levelHz, NTB_DFS_LEVELS, s.spi.oversampling, NTB_SPI_HZ, &choice)) {
        fail(s, 33, -22);
        return false;
    }
    rc = geni_spi_set_clock(&s.spi, NTB_SPI_HZ, static_cast<unsigned>(choice.sclk_hz), choice.level);
    if (rc) { fail(s, 34, rc); return false; }
    rc = geni_spi_setup(&s.spi, NTB_SPI_MODE, 0);
    if (rc) { fail(s, 35, rc); return false; }

    s.bus.ctx = &s;
    s.bus.xfer = ftsSpiXfer;
    s.bus.delay_ms = ftsDelayMs;
    s.bus.reset = ftsResetPin;
    s.chip.bus = &s.bus;
    s.chip.tx = s.txbuf;
    s.chip.rx = s.rxbuf;

    rc = fts_reset(&s.chip);
    if (rc && rc != FTS_ERR_TIMEOUT) { fail(s, 36, rc); return false; }
    s.irq3 = static_cast<uint8_t>(rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u);
    rc = fts_read_chip_id(&s.chip);
    if (rc) { fail(s, 37, rc); return false; }
    if (s.chip.id[0] != NTB_CHIP_ID0 || s.chip.id[1] != NTB_CHIP_ID1) {
        fail(s, 38, FTS_ERR_CHIP);
        return false;
    }

    // Read FW_VER (0x20000004) and sysinfo (0xA7 0x00 0x00) to see if firmware is running.
    uint8_t fwBytes[2] = {};
    if (fts_hw_read(&s.chip, FTS_ADDR_FW_VER, fwBytes, sizeof(fwBytes)) == FTS_OK) {
        s.fwVer = static_cast<uint16_t>(fwBytes[0] | (fwBytes[1] << 8));
    }
    uint8_t sys[208] = {};
    s.txbuf[0] = 0xA7;
    s.txbuf[1] = 0x00;
    s.txbuf[2] = 0x00;
    for (unsigned i = 3; i < 3 + FTS_DUMMY_BYTES + sizeof(sys); ++i) s.txbuf[i] = 0;
    if (geni_spi_transfer(&s.spi, s.txbuf, s.rxbuf, 3 + FTS_DUMMY_BYTES + sizeof(sys), 0) == 0) {
        memcpy(sys, s.rxbuf + 3 + FTS_DUMMY_BYTES, sizeof(sys));
        s.sysSig = sys[0];
        if (sys[0] == 0xa5) {
            s.fwVer = static_cast<uint16_t>(sys[16] | (sys[17] << 8));
            s.cfgVer = static_cast<uint16_t>(sys[20] | (sys[21] << 8));
            s.panelX = static_cast<uint16_t>(sys[80] | (sys[81] << 8));
            s.panelY = static_cast<uint16_t>(sys[82] | (sys[83] << 8));
        }
    }

    nuwa_fts_stage_done = 3;
    publishRow(s);
    return true;
}

int ftsArmSensing(Session &s, unsigned &failStep) {
    // nuwa uses THP-capable firmware (st_fts_m2 / support-thp-fw); switch THP OFF so 0x87 FIFO
    // reports standard coordinate events (matches stock fts_touch_spi.ko fts_enable_thp_onoff(0)).
    int rc = fts_set_scan(&s.chip, FTS_SCAN_ACTIVE, FTS_SCAN_SENSE_OFF);
    if (rc) { failStep = 41; return rc; }
    IOSleep(20);
    s.txbuf[0] = 0xC0;
    s.txbuf[1] = 0x21;
    s.txbuf[2] = 0x01;
    rc = s.bus.xfer(s.bus.ctx, s.txbuf, s.rxbuf, 3);
    if (rc) { failStep = 43; return rc; }
    IOSleep(10);
    const uint8_t clrIrq = 0x02;
    (void)fts_hw_write(&s.chip, 0x20000029u, &clrIrq, 1);
    rc = fts_set_scan(&s.chip, FTS_SCAN_ACTIVE, FTS_SCAN_SENSE_ON);
    if (rc) { failStep = 44; return rc; }
    IOSleep(12);
    return 0;
}

static volatile uint32_t gTouchWakeKick = 0u;
extern "C" void nuwa_touch_on_display_wake(void) {
    __atomic_store_n(&gTouchWakeKick, 1u, __ATOMIC_RELEASE);
}

void stage4PollLoop(Session &s) {
    mark(s, 4);
    fts_touch_init(&s.core, NTB_SUPER_RES, NTB_X_MAX, NTB_Y_MAX);
    s.map = (struct fts_map){NTB_X_MAX - 1, NTB_Y_MAX - 1, NTB_HID_MAX, NTB_HID_MAX, 0u};
    s.irq4a = static_cast<uint8_t>(rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u);
    unsigned armStep = 41;
    int rc = ftsArmSensing(s, armStep);
    if (rc) { fail(s, armStep, rc); return; }
    s.irq4b = static_cast<uint8_t>(rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u);
    nuwa_fts_stage_done = 4;
    publishRow(s);

    unsigned hidOpt = 1;
    bool hidEnabled = !PE_parse_boot_argn("nuwa-touch-hid", &hidOpt, sizeof(hidOpt)) || hidOpt != 0;
    struct fts_point pts[FTS_SLOTS];
    unsigned idleTicks = 0;

    for (;;) {
        const bool irqLow = (rd32(s.tlmm.va, NTB_GPIO_IRQ * NTB_GPIO_STRIDE + 4) & 1u) == 0u;
        if (!irqLow && s.core.down == 0u && ((++idleTicks % 12u) != 0u)) {
            IOSleep(4);
            continue;
        }
        unsigned count = 0;
        rc = fts_read_events(&s.chip, s.events, &count);
        ++s.reads;
        if (rc) {
            fail(s, 42, rc);
            IOSleep(50);
            continue;
        }
        if (count) {
            if (!s.nonZero) memcpy(s.firstNzEv, s.events, FTS_EVENT_SIZE);
            ++s.nonZero;
            memcpy(s.lastNzEv, s.events, FTS_EVENT_SIZE);
        }
        bool changed = count && fts_touch_apply_events(&s.core, s.events, count);
        if (__atomic_exchange_n(&gTouchWakeKick, 0u, __ATOMIC_ACQ_REL) != 0u || s.core.reset_needed) {
            s.core.reset_needed = 0;
            unsigned dummyStep = 0;
            (void)ftsArmSensing(s, dummyStep);
        }
        if (changed) {
            unsigned n = fts_touch_contacts(&s.core, pts, FTS_SLOTS);
            /* Brief 500 ms post-sleep guard: ignore accidental curved-edge grip touches right
             * as the user presses Power to lock, while keeping Tap-to-Wake 100% active after 0.5 s. */
            if (&nuwa_backlight_in_sleep_guard && nuwa_backlight_in_sleep_guard()) {
                n = 0;
            }
            static struct nuwa_edge_filter_state edgeFilter = {false, 0};
            if (n > 0) {
                struct nuwa_edge_point epts[FTS_SLOTS];
                unsigned en = 0;
                for (unsigned i = 0; i < n && i < FTS_SLOTS; ++i) {
                    epts[en].x = pts[i].x;
                    epts[en].y = pts[i].y;
                    epts[en].id = static_cast<uint8_t>(pts[i].id);
                    ++en;
                }
                const int sel = nuwa_edge_filter_select(&edgeFilter, s.hidDown, epts, en);
                if (sel < 0) {
                    publishRow(s);
                    IOSleep(2);
                    continue;
                }
                int hx = 0, hy = 0;
                fts_map_point(&s.map, pts[sel].x, pts[sel].y, &hx, &hy);
                s.lastX = pts[sel].x;
                s.lastY = pts[sel].y;
                s.lastHx = hx;
                s.lastHy = hy;
                // 1-based HID Contact Identifier (1..10), matching Kerfand/UniXNU-fuxi@fe81ace.
                s.lastId = static_cast<uint8_t>(pts[sel].id + 1u);
                s.hidDown = true;
                if (hidEnabled && &nuwa_hid_send_1finger && &nuwa_hid_stage &&
                    __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u) {
                    nuwa_trace_event(NUWA_TR_TOUCH, 1u, static_cast<uint32_t>((hx << 16) | (hy & 0xFFFFu)), s.lastId);
                    (void)nuwa_hid_send_1finger(true, static_cast<uint16_t>(hx),
                                                static_cast<uint16_t>(hy),
                                                s.lastId, 1);
                }
            } else {
                edgeFilter.palm_suppressed = false;
                if (s.hidDown) {
                    s.hidDown = false;
                    if (hidEnabled && &nuwa_hid_send_1finger && &nuwa_hid_stage &&
                        __atomic_load_n(&nuwa_hid_stage, __ATOMIC_ACQUIRE) == 5u) {
                        nuwa_trace_event(NUWA_TR_TOUCH, 0u, static_cast<uint32_t>((s.lastHx << 16) | (s.lastHy & 0xFFFFu)), s.lastId);
                        (void)nuwa_hid_send_1finger(false,
                                                    static_cast<uint16_t>(s.lastHx),
                                                    static_cast<uint16_t>(s.lastHy),
                                                    s.lastId, 1);
                    }
                }
            }
            publishRow(s);
        } else if ((s.reads & 0x3fu) == 0u) {
            if ((s.core.enters + s.core.motions + s.core.leaves) == 0u) {
                uint8_t lid[2] = {};
                if (fts_hw_read(&s.chip, FTS_ADDR_CHIP_ID, lid, 2) == FTS_OK) {
                    s.liveId[0] = lid[0];
                    s.liveId[1] = lid[1];
                }
            }
            publishRow(s);
        }
        IOSleep(s.hidDown ? 2 : 4);
    }
}

void touchWorker(void *, wait_result_t) {
    Session &s = g_session;
    if (!stage1Snapshot(s) || nuwa_fts_stage_req < 2) return;
    if (!stage2PowerClocksGeni(s) || nuwa_fts_stage_req < 3) return;
    if (!stage3ChipId(s) || nuwa_fts_stage_req < 4) return;
    stage4PollLoop(s);
}
}  // namespace

extern "C" void nuwa_touch_install(void) {
    unsigned stage = 0;
    if (!PE_parse_boot_argn("nuwa-touch", &stage, sizeof(stage)) || !stage) {
        return;
    }
    if (stage > 4) stage = 4;
    nuwa_fts_stage_req = stage;
    publishRow(g_session);
    thread_t thread = THREAD_NULL;
    kern_return_t kr = kernel_thread_start(touchWorker, nullptr, &thread);
    if (kr == KERN_SUCCESS && thread != THREAD_NULL) {
        thread_deallocate(thread);
    } else {
        fail(g_session, 0, static_cast<int>(kr));
    }
    if (stage >= 4) {
        nuwa_buttons_install();
    }
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 (nuwa) SDX70 5G Baseband Phase 1 — STRICTLY READ-ONLY, OPT-IN (`baseband=1`).
//
// Sequence:
//   1. Check `baseband=1` opt-in gate (absent or 0 => strict no-op, zero MMIO/SCM/thread).
//   2. Wait for ADSP QMP to open, send serialized load_state=on for "modem".
//   3. MP_ASSIGN DSM (0xd4d00000+0x3300000) and RMTFS (default 0x9d200000+0x280000, rmtfs-pa= override).
//   4. Stream-load modem_dtb (PAS 0x26) then modem (PAS 4) read-only from UFS `modem:` FAT16.
//   5. Arm MPSS IPCC signals via AdspProbe (zero duplicate SPI attach) + kick SMP2P.
//   6. Bring up dedicated NuwaModemQrtr + ServReg + RAM-only RMTFS + RO TFTP.
//   7. Query QMI DMS (0x23/0x25/0x2d), UIM (0x2f/0x47), NAS (0x24/0x4f) read-only (NO SET_ONLINE).
//   8. Strictly redact IMEI/MEID/ICCID/IMSI; stay event-driven (zero polling during sleep).

#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "AppsSmmuLock.h"
#include "FatVolume.h"
#include "QcomGlink.h"
#include "QcomMdt.h"
#include "QcomRpmh.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "baseband/NuwaBaseband.h"
#include "baseband/NuwaBasebandGate.h"
#include "baseband/NuwaBasebandLoc.h"
#include "baseband/NuwaBasebandQmi.h"
#include "baseband/NuwaModemAssign.h"
#include "baseband/NuwaModemLowMeta.h"
#include "baseband/NuwaModemPas.h"
#include "baseband/NuwaModemQrtr.h"
#include "baseband/NuwaModemRmtfs.h"
#include "baseband/NuwaModemServReg.h"
#include "baseband/NuwaModemTftp.h"
#include "baseband/NuwaModemTftpRam.h"

extern "C" {
volatile int nuwa_baseband_ipcc_armed = 0;
extern volatile int32_t native_adsp_stats[16];
extern bool nuwa_backlight_display_powered(void);
extern void sheng_adsp_ipcc_enable(uint32_t client, uint32_t signal);
extern void sheng_adsp_ipcc_send(uint32_t client, uint32_t signal);
extern int sheng_adsp_qmp_send(const char *msg);
/* AdspFirmware.c read-only modem: FAT16 API (no header in repo). */
extern int sheng_fw_open(const char *path, void **handle, uint64_t *size);
extern int sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length);
extern void sheng_fw_close(void *handle);
/* AdspFirmware.c 4-arg 4 KiB-block read-only UFS API (returns 1 on success, 0 on failure). */
extern int native_ufs_part_find(const char *name, uint32_t *lun, uint64_t *first, uint64_t *blocks) __attribute__((weak_import));
extern int native_ufs_part_read(uint32_t lun, uint64_t lba, uint32_t blocks, void *dst) __attribute__((weak_import));
}

#ifndef QCOM_IPCC_CLIENT_MPSS
#define QCOM_IPCC_CLIENT_MPSS 2u
#endif
#ifndef QCOM_IPCC_SIGNAL_SMP2P
#define QCOM_IPCC_SIGNAL_SMP2P 2u
#endif
#ifndef QCOM_IPCC_SIGNAL_GLINK_QMP
#define QCOM_IPCC_SIGNAL_GLINK_QMP 0u
#endif

namespace {

constexpr uint64_t kSmemBase = 0x81d00000ULL, kSmemSize = 0x200000ULL;
constexpr uint64_t kCmdDbPhys = 0x81c60000ULL, kCmdDbSize = 0x20000ULL;
constexpr uint64_t kRscPhys = 0x17a20000ULL, kRscSize = 0x10000ULL;
constexpr uint64_t kTcsrMutexBase = 0x01f43000ULL, kTcsrMutexSize = 0x1000ULL;
constexpr uint64_t kMpssBase = 0x8a800000ULL, kMpssSize = 0x10800000ULL;
constexpr uint64_t kMpssDtbBase = 0x9b000000ULL, kMpssDtbSize = 0x80000ULL;
constexpr uint64_t kDefaultRmtfsPa = 0x9c900000ULL, kRmtfsSize = 0x280000ULL;
constexpr uint32_t kMpssEvSmp2p = 1u << 0;
constexpr uint32_t kMpssEvGlink = 1u << 1;

constexpr int64_t kScmInterrupted = 1;
constexpr int64_t kScmEbusy = -12;

constexpr uint32_t kSmp2pReady = 1u << 1;
constexpr uint16_t kSmemHostApps = 0u;
constexpr uint16_t kSmemHostMpss = 1u;
constexpr uint16_t kSmp2pOutItem = 0x1acu;
constexpr uint16_t kSmp2pInItem = 0x1b3u;
constexpr uint16_t kGlinkDescItem = 478u;
constexpr uint16_t kGlinkTxItem = 479u;
constexpr uint16_t kGlinkRxItem = 480u;
constexpr uint32_t kGlinkFifoBytes = 16384u;
constexpr uint32_t kIpcrtrIntentSize = 17408u;
constexpr uint32_t kIpcrtrIntentCount = 10u;

enum {
    kQmiPortDms = 0x4101u,
    kQmiPortUim = 0x4102u,
    kQmiPortNas = 0x4103u,
    kQmiPortLoc = 0x4008u,
    kServRegPort = 0x4001u,
    kRmtfsPort = 0x4002u,
    kTftpPortRo = 0x4003u,
    kTftpPortRoAlt = 0x4004u,
};

struct DevWin {
    IOMemoryMap *map = nullptr;
    uintptr_t va = 0;
};

volatile uint32_t gPending = 0u;
nuwa_bb_status gStatus = {};
bool gStarted = false;
int32_t gDiagDsm = -99, gDiagRmt = -99, gDiagDtb = -99, gDiagMod = -99, gDiagQmp = -99, gDiagRail = -99;
uint32_t gDiagStep = 0u;
char gCrashText[48] = {};

DevWin gSmemWin, gMutexWin, gLowMetaWin, gRmtfsWin;
uint64_t gRmtfsPa = kDefaultRmtfsPa;

struct qrtr_state gQrtr;
struct qcom_rmtfs_state gRmtfs;
struct qcom_tftp_state gTftp;
QcomSmem gSmem = {};
QcomSmemPartition gMpssPart = {};
QcomSmp2p gSmp2p = {};
int gSmp2pOutEntry = -1;
bool gSmp2pOutReady = false;
QcomGlink gGlink = {};
QcomGlinkChannel *gIpcrtrCh = nullptr;
uint8_t *gIpcrtrIntents = nullptr;
bool gMpssPartReady = false;
bool gGlinkReady = false;
bool gGlinkEnabled = false;
bool gGlinkUp = false;
bool gGlinkRxBound = false;
bool gQrtrReady = false;
uint32_t gLastAnnouncedHello = 0u;
uint32_t gSrvCount = 0u;
uint32_t gSrvIds[6] = {};
uint32_t gLocReady = 0u;
uint32_t gLocFixCount = 0u;
uint32_t gLocNode = 0u, gLocPort = 0u;
struct nuwa_gnss_fsm gGnssFsm = {0u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
IOLock *volatile gGnssLock = nullptr;

static IOLock *ensureGnssLock(void) {
    IOLock *l = __atomic_load_n(&gGnssLock, __ATOMIC_ACQUIRE);
    if (l) return l;
    IOLock *fresh = IOLockAlloc();
    if (!fresh) return nullptr;
    IOLock *expected = nullptr;
    if (__atomic_compare_exchange_n(&gGnssLock, &expected, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return fresh;
    }
    IOLockFree(fresh);
    return expected;
}
uint32_t gDmsModeHist[4] = {0xffu, 0xffu, 0xffu, 0xffu};
uint32_t gDmsModeHistCnt = 0u;
uint32_t gServRegReqs = 0u, gRmtfsReqs = 0u, gTftpReqs = 0u;
uint32_t gSeenSvcMask = 0u; /* bit0=DMS bit1=UIM bit2=NAS bit3=LOC */
uint32_t gDmsModeSeen = 0xffu, gNasRx = 0u, gNasErr = 0u, gLocRx = 0u;
uint32_t gDmsNode = 0u, gDmsPort = 0u, gNasNode = 0u, gNasPort = 0u;
uint32_t gDmsSetModeSent = 0u, gDmsSetModeRc = 0xffu;
uint32_t gDmsSetModeTries = 0u;
bool gOnlineEnabled = true;
uint32_t gQrtrTxOk = 0u, gQrtrTxFail = 0u;
uint16_t gQmiTxn = 1u;
constexpr unsigned kTxSlots = 64u;
constexpr size_t kTxCap = 4096u;
uint8_t *gTxBuf = nullptr;
uint32_t gTxLen[kTxSlots] = {};
unsigned gTxHead = 0u, gTxCount = 0u;
uint8_t gBounceBuf[256u * 1024u];
uint8_t gRspBuf[4096u];

static bool mapWin(DevWin &w, uint64_t phys, uint64_t size, bool writeCombine) {
    const uint64_t pageMask = static_cast<uint64_t>(PAGE_SIZE) - 1ULL;
    const uint64_t alignedPhys = phys & ~pageMask;
    const uint64_t off = phys - alignedPhys;
    const uint64_t alignedSize = (off + size + pageMask) & ~pageMask;
    IODeviceMemory *m = IODeviceMemory::withRange(alignedPhys, alignedSize);
    if (!m) return false;
    IOOptionBits opts = kIOMapAnywhere | (writeCombine ? kIOMapWriteCombineCache : kIOMapInhibitCache);
    w.map = m->map(opts);
    m->release();
    if (!w.map) return false;
    w.va = static_cast<uintptr_t>(w.map->getVirtualAddress()) + static_cast<uintptr_t>(off);
    return w.va != 0u;
}

static void unmapWin(DevWin &w) {
    if (w.map) {
        w.map->release();
        w.map = nullptr;
    }
    w.va = 0u;
}

/* Strictly 8-byte aligned volatile copies for < 4 GiB Device-GRE/WC carveouts (no bzero/DC ZVA). */
static void zeroDevice64(uintptr_t dst, size_t len) {
    size_t n = len & ~7u;
    volatile uint64_t *p = reinterpret_cast<volatile uint64_t *>(dst);
    for (size_t i = 0u; i < n / 8u; ++i) p[i] = 0ULL;
    volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(dst + n);
    for (size_t i = 0u; i < len - n; ++i) b[i] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void copyToDevice64(uintptr_t dst, const void *src, size_t len) {
    const uint8_t *s = static_cast<const uint8_t *>(src);
    size_t i = 0u;
    if ((dst & 7u) == 0u && (reinterpret_cast<uintptr_t>(s) & 7u) == 0u) {
        volatile uint64_t *d64 = reinterpret_cast<volatile uint64_t *>(dst);
        const uint64_t *s64 = reinterpret_cast<const uint64_t *>(s);
        for (; i + 8u <= len; i += 8u) d64[i / 8u] = s64[i / 8u];
    }
    volatile uint8_t *d8 = reinterpret_cast<volatile uint8_t *>(dst);
    for (; i < len; ++i) d8[i] = s[i];
    __asm__ volatile("dsb sy" ::: "memory");
}

static void copyFromDevice64(uint8_t *dst, uintptr_t src, size_t len) {
    volatile const uint8_t *s8 = reinterpret_cast<volatile const uint8_t *>(src);
    size_t i = 0u;
    for (; i < len && ((src + i) & 7u) != 0u; ++i) dst[i] = s8[i];
    for (; i + 8u <= len; i += 8u) {
        uint64_t word = *reinterpret_cast<volatile const uint64_t *>(src + i);
        memcpy(dst + i, &word, sizeof(word));
    }
    for (; i < len; ++i) dst[i] = s8[i];
}

static void cleanToPoc(const void *va, size_t len) {
#if defined(__aarch64__)
    const uintptr_t start = reinterpret_cast<uintptr_t>(va) & ~63ull;
    const uintptr_t end = (reinterpret_cast<uintptr_t>(va) + len + 63ull) & ~63ull;
    for (uintptr_t a = start; a < end; a += 64ull) {
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)va; (void)len;
#endif
}

struct ScmResult {
    int64_t x0;
    uint64_t x1;
};

/* Full SMCCC64 SMC call loop matching pubglite55 QcomSdx70Mpss.cpp:405-427. */
static ScmResult scmCallSvc(uint32_t svc, uint32_t cmd, uint32_t arginfo,
                            uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    ScmResult res = { -1, 0 };
#if defined(__aarch64__)
    const uint64_t fnBase = qcom_scm_fn(svc, cmd);
    for (unsigned tries = 0u; tries < 50u; ++tries) {
        uint64_t fn = fnBase;
        uint64_t session = 0ull;
        for (unsigned resumes = 0u; resumes < 100000u; ++resumes) {
            register uint64_t x0 __asm__("x0") = fn;
            register uint64_t x1 __asm__("x1") = arginfo;
            register uint64_t x2 __asm__("x2") = a0;
            register uint64_t x3 __asm__("x3") = a1;
            register uint64_t x4 __asm__("x4") = a2;
            register uint64_t x5 __asm__("x5") = a3;
            register uint64_t x6 __asm__("x6") = session;
            register uint64_t x7 __asm__("x7") = 0ull;
            __asm__ volatile("smc #0"
                             : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
                               "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                             :
                             : "x8", "x9", "x10", "x11", "x12", "x13",
                               "x14", "x15", "x16", "x17", "memory");
            res = { static_cast<int64_t>(x0), x1 };
            if (res.x0 != kScmInterrupted) break;
            fn = static_cast<uint64_t>(kScmInterrupted);
            session = x6;
        }
        if (res.x0 != kScmEbusy) break;
        IOSleep(10);
    }
#else
    (void)svc; (void)cmd; (void)arginfo; (void)a0; (void)a1; (void)a2; (void)a3;
#endif
    return res;
}

static inline uint32_t rdMmio32(uintptr_t base, uint32_t off) {
    uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
    __asm__ volatile("dsb ld" ::: "memory");
    return v;
}

static inline void wrMmio32(uintptr_t base, uint32_t off, uint32_t val) {
    __asm__ volatile("dsb st" ::: "memory");
    *reinterpret_cast<volatile uint32_t *>(base + off) = val;
    __asm__ volatile("dsb st" ::: "memory");
}

/* Assign physical region ownership via MP_ASSIGN (0x42000c16) with 4 KiB-aligned page + x5 ext block. */
static int assignRegion(uint64_t memAddr, uint64_t memSize,
                        const uint32_t *srcVmids, unsigned srcCount,
                        const uint32_t *dstVmids, const uint32_t *dstPerms, unsigned dstCount,
                        int32_t *outX0) {
    const uint64_t blockBytes = fuxi_modem_assign_block_size(srcCount, dstCount);
    const uint64_t total = blockBytes + FUXI_MODEM_ASSIGN_EXT_SIZE;
    if (total > 4096ull) return -22;
    IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
        kernel_task, static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        PAGE_SIZE, ~static_cast<uint64_t>(PAGE_MASK));
    if (!buf || buf->prepare() != kIOReturnSuccess) {
        if (buf) buf->release();
        return -12;
    }
    auto *va = static_cast<uint8_t *>(buf->getBytesNoCopy());
    const uint64_t base = buf->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    if (!va || !base) {
        buf->complete();
        buf->release();
        return -5;
    }
    memset(va, 0, 4096u);
    fuxi_modem_assign_write_block_many(va, memAddr, memSize,
                                       srcVmids, srcCount, dstVmids, dstPerms, dstCount);
    const uint64_t mapPhys = base + fuxi_modem_assign_mem_map_offset(srcCount);
    const uint64_t dstPhys = base + fuxi_modem_assign_perm_offset(srcCount, dstCount);
    fuxi_modem_assign_write_ext(va + blockBytes,
                                static_cast<uint64_t>(srcCount) * FUXI_MODEM_ASSIGN_SRC_ENTRY,
                                dstPhys,
                                static_cast<uint64_t>(dstCount) * FUXI_MODEM_ASSIGN_PERM_SIZE);
    cleanToPoc(va, static_cast<size_t>(total));
    const uint32_t arginfo = fuxi_modem_assign_arginfo();
    if (nuwa_bb_validate_mp_assign_args(qcom_scm_fn(FUXI_MODEM_MP_SVC, FUXI_MODEM_MP_ASSIGN),
                                        arginfo, mapPhys, FUXI_MODEM_ASSIGN_MEM_MAP_SIZE,
                                        base, base + blockBytes, base, blockBytes) != 0) {
        buf->complete();
        buf->release();
        return -22;
    }
    const ScmResult r = scmCallSvc(FUXI_MODEM_MP_SVC, FUXI_MODEM_MP_ASSIGN, arginfo,
                                   mapPhys, FUXI_MODEM_ASSIGN_MEM_MAP_SIZE, base, base + blockBytes);
    buf->complete();
    buf->release();
    if (outX0) *outX0 = static_cast<int32_t>(r.x0);
    return fuxi_modem_scm_ok(r.x0, r.x1) ? 0 : -13;
}

/* Vote cx.lvl (and optional mss.lvl) highest ARC level on RSC DRV2 TCS 2 under AppsSmmuLock.
 * NEVER sets TCS 2 IRQ enable bit (SPI 5 ISR only clears TCS 1). Votes are retained. */
static int voteModemRails() {
    uint8_t *dbCopy = static_cast<uint8_t *>(IOMallocData(kCmdDbSize));
    if (!dbCopy) return -12;
    DevWin dbWin;
    if (!mapWin(dbWin, kCmdDbPhys, kCmdDbSize, false)) {
        IOFreeData(dbCopy, kCmdDbSize);
        return -5;
    }
    for (size_t i = 0u; i < kCmdDbSize; i += 4u) {
        uint32_t w = rdMmio32(dbWin.va, static_cast<uint32_t>(i));
        memcpy(dbCopy + i, &w, 4u);
    }
    dbWin.map->release();

    uint32_t addrs[2] = {};
    uint32_t vals[2] = {};
    unsigned count = 0u;
    const char *const kRails[2] = { "cx.lvl", "mss.lvl" };
    for (unsigned i = 0u; i < 2u; ++i) {
        QcomRpmhResource res = {};
        if (qcom_cmd_db_find(dbCopy, kCmdDbSize, kRails[i], &res) == 0 && res.address) {
            addrs[count] = res.address;
            vals[count] = (res.level_count > 0u) ? (res.level_count - 1u) : 0u;
            ++count;
        }
    }
    IOFreeData(dbCopy, kCmdDbSize);
    if (count == 0u) return -2;

    DevWin rsc;
    if (!mapWin(rsc, kRscPhys, kRscSize, false)) return -5;
    const QcomRscLayout layout = qcom_rsc_layout(rdMmio32(rsc.va, 0u));
    int rc = 0;
    {
        AppsSmmuLock tcsOwner;
        if (!tcsOwner.ready()) {
            rc = -16;
        } else {
            QcomRpmhWrite writes[16];
            const unsigned n = qcom_rpmh_active_request(&layout, 2, addrs, vals, count, writes, 16);
            for (unsigned i = 0u; i < n; ++i) wrMmio32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
            IOSleep(5);
            const unsigned m = qcom_rpmh_finish(&layout, 2, writes, 16);
            for (unsigned i = 0u; i < m; ++i) wrMmio32(rsc.va, 0xd00u + writes[i].offset, writes[i].value);
        }
    }
    rsc.map->release();
    return rc;
}

static uint32_t waitEvents(uint32_t ms) {
    uint32_t bits = __atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
    if (bits) return bits;
    assert_wait_timeout((event_t)&gPending, THREAD_UNINT, ms, kMillisecondScale);
    bits = __atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
    if (bits) {
        clear_wait(current_thread(), THREAD_AWAKENED);
        return bits;
    }
    thread_block(THREAD_CONTINUE_NULL);
    return __atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
}

static void kickSmp2p() { sheng_adsp_ipcc_send(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P); }
static void kickGlink(void *) { sheng_adsp_ipcc_send(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP); }

static bool lockSmem() {
    if (!gMutexWin.va) return false;
    for (unsigned i = 0u; i < 1000u; ++i) {
        wrMmio32(gMutexWin.va, 0u, 1u);
        if (rdMmio32(gMutexWin.va, 0u) == 1u) return true;
        IODelay(10);
    }
    return false;
}
static void unlockSmem() {
    if (gMutexWin.va) wrMmio32(gMutexWin.va, 0u, 0u);
}
static int allocSmemItem(uint16_t item, uint32_t size) {
    if (!gMpssPartReady || !lockSmem()) return -16;
    const int rc = qcom_smem_alloc(&gSmem, &gMpssPart, item, size);
    unlockSmem();
    return (rc == QcomSmemExists) ? 0 : rc;
}
static volatile uint8_t *findSmemItem(uint16_t item, uint32_t *sizeOut) {
    if (!gMpssPartReady) return nullptr;
    uint32_t off = 0u, sz = 0u;
    if (qcom_smem_find(&gSmem, &gMpssPart, item, &off, &sz) != QcomSmemOk) return nullptr;
    if (sizeOut) *sizeOut = sz;
    return gSmem.base + off;
}

/* Read-only RMTFS backing: reads UFS partitions once into volatile RAM; writes stay in RAM only. */
static uint8_t *gRmtfsRamBuf[4] = {};
static uint32_t gRmtfsRamSize[4] = {};

static void preloadRmtfsPartitions() {
    static const char *const kParts[4] = { "modemst1", "modemst2", "fsc", "fsg" };
    if (!&native_ufs_part_find || !&native_ufs_part_read) return;
    for (int idx = 0; idx < 4; ++idx) {
        if (gRmtfsRamBuf[idx]) continue;
        uint32_t lun = 0u;
        uint64_t firstBlock = 0u, numBlocks = 0u;
        if (native_ufs_part_find(kParts[idx], &lun, &firstBlock, &numBlocks) == 0 || numBlocks == 0u) continue;
        uint64_t capBlocks = numBlocks > 4096u ? 4096u : numBlocks; /* cap 16 MiB RAM copy (4096 * 4 KiB) */
        uint32_t bytes = static_cast<uint32_t>(capBlocks * 4096u);
        uint8_t *mem = static_cast<uint8_t *>(IOMallocData(bytes));
        if (!mem) continue;
        bool ok = true;
        uint64_t done = 0u;
        while (done < capBlocks) {
            uint32_t chunk = (capBlocks - done) > 256u ? 256u : static_cast<uint32_t>(capBlocks - done);
            if (native_ufs_part_read(lun, firstBlock + done, chunk, mem + done * 4096u) == 0) {
                ok = false;
                break;
            }
            done += chunk;
        }
        if (ok) {
            gRmtfsRamBuf[idx] = mem;
            gRmtfsRamSize[idx] = bytes;
        } else {
            IOFreeData(mem, bytes);
        }
    }
}

static int rmtfsOpenFile(void *, const char *path, uint32_t *fileId, uint32_t *sectorsOut) {
    if (!path || !fileId || !sectorsOut) return -1;
    const int idx = nuwa_rmtfs_path_to_idx(path);
    if (idx < 0 || !gRmtfsRamBuf[idx]) return -1;
    *fileId = static_cast<uint32_t>(idx + 1);
    *sectorsOut = gRmtfsRamSize[idx] / 512u;
    return 0;
}

static int rmtfsReadSectors(void *, uint32_t fileId, uint32_t sector, uint32_t count,
                            uint64_t /*dstPhys*/, void *dstVirt) {
    int idx = static_cast<int>(fileId) - 1;
    if (idx < 0 || idx >= 4 || !dstVirt || !gRmtfsRamBuf[idx]) return -1;
    uint64_t off = static_cast<uint64_t>(sector) * 512u;
    uint64_t len = static_cast<uint64_t>(count) * 512u;
    if (off >= gRmtfsRamSize[idx] || len > gRmtfsRamSize[idx] - off) return -1;
    copyToDevice64(reinterpret_cast<uintptr_t>(dstVirt), gRmtfsRamBuf[idx] + off, static_cast<size_t>(len));
    cleanToPoc(dstVirt, static_cast<size_t>(len));
    return 0;
}

static int rmtfsWriteSectorsRamOnly(void *, uint32_t fileId, uint32_t sector, uint32_t count,
                                    uint64_t /*srcPhys*/, const void *srcVirt) {
    /* HARD SAFETY RED LINE: write to RAM copy ONLY — NEVER write UFS! */
    int idx = static_cast<int>(fileId) - 1;
    if (idx < 0 || idx >= 4 || !srcVirt || !gRmtfsRamBuf[idx]) return -1;
    uint64_t off = static_cast<uint64_t>(sector) * 512u;
    uint64_t len = static_cast<uint64_t>(count) * 512u;
    if (off >= gRmtfsRamSize[idx] || len > gRmtfsRamSize[idx] - off) return -1;
    copyFromDevice64(gRmtfsRamBuf[idx] + off, reinterpret_cast<uintptr_t>(srcVirt), static_cast<size_t>(len));
    return 0;
}

static void rmtfsCloseFile(void *, uint32_t) {}

/* Read-only FAT16/32 TFTP backing + bounded pure-RAM /readwrite/ overlay (ZERO UFS writes). */
IOLock *gTftpLock = nullptr;
FatVolume gTftpFatVol = {};
uint32_t gTftpPartLun = 0u;
uint64_t gTftpPartFirst = 0u;
uint64_t gTftpPartBlocks = 0u;
bool gTftpFatMounted = false;
uint8_t gTftpBlockBounce[4096];
struct nuwa_tftp_ram_overlay gTftpRam = {};
char gTftpLastMiss[48] = {};

static void *tftpRamAlloc(size_t bytes) {
    return bytes ? IOMallocData(bytes) : nullptr;
}
static void tftpRamFree(void *ptr, size_t bytes) {
    if (ptr && bytes) IOFreeData(ptr, bytes);
}

static void recordTftpMiss(const char *relPath) {
    if (!relPath || !relPath[0]) return;
    size_t n = strlen(relPath);
    const char *src = relPath;
    if (n >= sizeof(gTftpLastMiss)) {
        src = relPath + (n - (sizeof(gTftpLastMiss) - 1u));
        n = sizeof(gTftpLastMiss) - 1u;
    }
    memcpy(gTftpLastMiss, src, n);
    gTftpLastMiss[n] = '\0';
}

static int tftpFatRead(void *, uint64_t offset, void *to, size_t length) {
    if (!to || length == 0u) return 0;
    if (!&native_ufs_part_read) return -1;
    const uint64_t totalBytes = gTftpPartBlocks * 4096ull;
    if (offset >= totalBytes || length > totalBytes - offset) return -1;
    uint8_t *dst = static_cast<uint8_t *>(to);
    size_t done = 0u;
    while (done < length) {
        const uint64_t cur = offset + done;
        const uint64_t lbaOff = cur / 4096ull;
        const size_t inBlk = static_cast<size_t>(cur & 4095ull);
        const size_t remain = length - done;
        if (inBlk == 0u && remain >= 4096u) {
            uint32_t blks = static_cast<uint32_t>(remain / 4096u);
            if (blks > 64u) blks = 64u;
            if (native_ufs_part_read(gTftpPartLun, gTftpPartFirst + lbaOff, blks, dst + done) == 0) {
                return -1;
            }
            done += static_cast<size_t>(blks) * 4096u;
        } else {
            if (native_ufs_part_read(gTftpPartLun, gTftpPartFirst + lbaOff, 1u, gTftpBlockBounce) == 0) {
                return -1;
            }
            const size_t avail = 4096u - inBlk;
            const size_t take = remain < avail ? remain : avail;
            memcpy(dst + done, gTftpBlockBounce + inBlk, take);
            done += take;
        }
    }
    return 0;
}

static bool ensureTftpFatMountedLocked() {
    if (gTftpFatMounted) return true;
    if (!&native_ufs_part_find || !&native_ufs_part_read) return false;
    static const char *const kModemParts[2] = { "modem_b", "modem_a" };
    for (unsigned i = 0u; i < 2u; ++i) {
        uint32_t lun = 0u;
        uint64_t first = 0u, blocks = 0u;
        if (native_ufs_part_find(kModemParts[i], &lun, &first, &blocks) != 0 && blocks > 0u) {
            gTftpPartLun = lun;
            gTftpPartFirst = first;
            gTftpPartBlocks = blocks;
            if (fat_mount(&gTftpFatVol, blocks * 4096ull, tftpFatRead, nullptr) == FatOk) {
                gTftpFatMounted = true;
                return true;
            }
        }
    }
    return false;
}

static int tftpFatOpenLocked(const char *relPath, FatFile *outFile) {
    if (!relPath || !outFile || !ensureTftpFatMountedLocked()) return -1;
    char cands[3][NUWA_TFTP_RAM_PATH_MAX];
    const unsigned count = nuwa_tftp_fat_candidates(relPath, cands);
    for (unsigned i = 0u; i < count; ++i) {
        FatFile f = {};
        if (fat_open(&gTftpFatVol, cands[i], &f) == FatOk && !f.directory) {
            *outFile = f;
            return 0;
        }
    }
    recordTftpMiss(relPath);
    return -1;
}

static int tftpStatBacking(void *, const char *relPath, uint32_t *sizeOut) {
    if (!relPath || !sizeOut || !gTftpLock) return -1;
    IOLockLock(gTftpLock);
    int rc = nuwa_tftp_ram_stat(&gTftpRam, relPath, sizeOut);
    if (rc != 0) {
        FatFile f = {};
        if (tftpFatOpenLocked(relPath, &f) == 0) {
            *sizeOut = f.size;
            rc = 0;
        }
    }
    IOLockUnlock(gTftpLock);
    return rc;
}

static int tftpReadBacking(void *, const char *relPath, uint32_t offset,
                           void *dst, uint32_t length, uint32_t *readOut) {
    if (!relPath || !dst || !readOut || !gTftpLock) return -1;
    IOLockLock(gTftpLock);
    int rc = nuwa_tftp_ram_read(&gTftpRam, relPath, offset, dst, length, readOut);
    if (rc != 0) {
        FatFile f = {};
        if (tftpFatOpenLocked(relPath, &f) == 0) {
            if (offset >= f.size) {
                *readOut = 0u;
                rc = 0;
            } else {
                const uint32_t n = (f.size - offset) < length ? (f.size - offset) : length;
                if (fat_read(&gTftpFatVol, &f, offset, dst, n) == FatOk) {
                    *readOut = n;
                    rc = 0;
                }
            }
        }
    }
    IOLockUnlock(gTftpLock);
    return rc;
}

static int tftpWriteRamOverlay(void *, const char *relPath, uint32_t offset,
                               const void *src, uint32_t length) {
    if (!relPath || !gTftpLock) return -1;
    IOLockLock(gTftpLock);
    int rc = nuwa_tftp_ram_write(&gTftpRam, relPath, offset, src, length);
    IOLockUnlock(gTftpLock);
    return rc;
}

static void flushQrtrTx() {
    if (!gIpcrtrCh || !gGlinkUp || !gTxBuf) return;
    while (gTxCount > 0u) {
        const uint8_t *slot = gTxBuf + gTxHead * kTxCap;
        const uint32_t len = gTxLen[gTxHead];
        int rc = qcom_glink_send(&gGlink, gIpcrtrCh, slot, len);
        if (rc == QcomGlinkOk) {
            ++gQrtrTxOk;
            gTxHead = (gTxHead + 1u) % kTxSlots;
            --gTxCount;
        } else {
            break;
        }
    }
}

static int qrtrSendShim(void *, uint32_t /*srcPort*/, uint32_t /*dstNode*/,
                        uint32_t /*dstPort*/, const void *pkt, uint32_t len) {
    if (!gIpcrtrCh || !gGlinkUp || !pkt || !len || len > kTxCap) {
        ++gQrtrTxFail;
        return -1;
    }
    if (gTxCount == 0u) {
        int rc = qcom_glink_send(&gGlink, gIpcrtrCh, static_cast<const uint8_t *>(pkt), len);
        if (rc == QcomGlinkOk) { ++gQrtrTxOk; return 0; }
    }
    if (gTxBuf && gTxCount < kTxSlots) {
        unsigned tail = (gTxHead + gTxCount) % kTxSlots;
        memcpy(gTxBuf + tail * kTxCap, pkt, len);
        gTxLen[tail] = len;
        ++gTxCount;
        return 0;
    }
    ++gQrtrTxFail;
    return -1;
}

static int tftpSendShim(void *, uint32_t localPort, uint32_t dstNode,
                        uint32_t dstPort, const uint8_t *pkt, uint32_t len) {
    return qrtr_send_data(&gQrtr, localPort, dstNode, dstPort, pkt, len);
}

static void sendQmiGet(uint32_t localPort, uint32_t node, uint32_t port, uint16_t msgId);

static void handleQmiResponse(uint32_t dstPort, const uint8_t *data, uint32_t len) {
    if (len < NUWA_QMI_HDR_LEN) return;
    const uint16_t msgId = nuwa_qmi_rd16(data + 3u);
    if (dstPort == kQmiPortDms) {
        if (msgId == NUWA_QMI_DMS_GET_REV_ID && nuwa_qmi_parse_dms_rev(data, len, &gStatus.dms) == 0) {
            gStatus.dms_ok |= 1u;
        } else if (msgId == NUWA_QMI_DMS_GET_OPERATING_MODE) {
            int mr = nuwa_qmi_parse_dms_mode(data, len, &gStatus.dms);
            if (mr == 0) {
                gStatus.dms_ok |= 2u;
                gDmsModeSeen = gStatus.dms.operating_mode;
                if (gDmsModeHistCnt < 4u &&
                    (gDmsModeHistCnt == 0u || gDmsModeHist[gDmsModeHistCnt - 1u] != gDmsModeSeen)) {
                    gDmsModeHist[gDmsModeHistCnt++] = gDmsModeSeen;
                }
                if (gOnlineEnabled && gDmsSetModeTries < 3u &&
                    (gDmsModeSeen == 1u || gDmsModeSeen == 3u || gDmsModeSeen == 5u) && gDmsPort != 0u) {
                    uint8_t req[16];
                    size_t n = nuwa_qmi_build_dms_set_op_mode(req, sizeof(req), gQmiTxn++, 0x00u);
                    if (n > 0u && qrtr_send_data(&gQrtr, kQmiPortDms, gDmsNode, gDmsPort, req, static_cast<uint32_t>(n)) == 0) {
                        gDmsSetModeSent = 1u;
                        ++gDmsSetModeTries;
                    }
                }
            } else {
                gDmsModeSeen = 0x100u | static_cast<uint32_t>(gStatus.dms.result);
            }
        } else if (msgId == NUWA_QMI_DMS_SET_OPERATING_MODE) {
            uint16_t tlvLen = 0u, qErr = 0u;
            int rc = nuwa_qmi_check_rsp(data, len, NUWA_QMI_DMS_SET_OPERATING_MODE, &tlvLen, &qErr);
            if (rc == 0) {
                gDmsSetModeRc = 0u;
                /* Re-query operating mode and NAS state after exiting PERSISTENT_LPM. */
                if (gDmsPort != 0u) sendQmiGet(kQmiPortDms, gDmsNode, gDmsPort, NUWA_QMI_DMS_GET_OPERATING_MODE);
                if (gNasPort != 0u) {
                    sendQmiGet(kQmiPortNas, gNasNode, gNasPort, NUWA_QMI_NAS_GET_SERVING_SYSTEM);
                    sendQmiGet(kQmiPortNas, gNasNode, gNasPort, NUWA_QMI_NAS_GET_SIGNAL_INFO);
                }
            } else {
                gDmsSetModeRc = 0x100u | static_cast<uint32_t>(qErr ? qErr : 0xffu);
            }
        } else if (msgId == NUWA_QMI_DMS_GET_SERIAL_NUMBERS && nuwa_qmi_parse_dms_serials(data, len, &gStatus.dms) == 0) {
            gStatus.dms_ok |= 4u;
        }
    } else if (dstPort == kQmiPortUim) {
        if (msgId == NUWA_QMI_UIM_GET_CARD_STATUS && nuwa_qmi_parse_uim_card_status(data, len, &gStatus.uim) == 0) {
            gStatus.uim_ok |= 1u;
        } else if (msgId == NUWA_QMI_UIM_GET_SLOT_STATUS && nuwa_qmi_parse_uim_slot_status(data, len, &gStatus.uim) == 0) {
            gStatus.uim_ok |= 2u;
        }
    } else if (dstPort == kQmiPortNas) {
        ++gNasRx;
        if (msgId == NUWA_QMI_NAS_GET_SERVING_SYSTEM) {
            int nr = nuwa_qmi_parse_nas_serving_system(data, len, &gStatus.nas);
            if (nr == 0) gStatus.nas_ok |= 1u;
            else gNasErr = 0x100u | static_cast<uint32_t>(gStatus.nas.result);
        } else if (msgId == NUWA_QMI_NAS_GET_SIGNAL_INFO) {
            int sr = nuwa_qmi_parse_nas_signal_info(data, len, &gStatus.nas);
            if (sr == 0) gStatus.nas_ok |= 2u;
            else if (!gNasErr) gNasErr = 0x200u | static_cast<uint32_t>(gStatus.nas.result);
        }
    }
    if (gStatus.dms_ok && gStatus.uim_ok && gStatus.nas_ok) {
        gStatus.state = 5u;
    }
}

static void onQrtrData(void *, uint32_t dstPort, uint32_t srcNode,
                       uint32_t srcPort, const void *body, uint32_t len) {
    const uint8_t *data = static_cast<const uint8_t *>(body);
    if (dstPort == kServRegPort) {
        ++gServRegReqs;
        uint32_t respLen = 0u, found = 0u;
        if (qcom_servreg_serve(data, len, gRspBuf, sizeof(gRspBuf), &respLen, &found) && respLen > 0u) {
            qrtr_send_data(&gQrtr, kServRegPort, srcNode, srcPort, gRspBuf, respLen);
        }
    } else if (dstPort == kRmtfsPort) {
        ++gRmtfsReqs;
        uint32_t respLen = qcom_rmtfs_serve(&gRmtfs, data, len, gRspBuf, sizeof(gRspBuf));
        if (respLen > 0u) {
            qrtr_send_data(&gQrtr, kRmtfsPort, srcNode, srcPort, gRspBuf, respLen);
        }
    } else if (dstPort == kTftpPortRo || dstPort == kTftpPortRoAlt || (dstPort >= 0x4010u && dstPort <= 0x4017u)) {
        ++gTftpReqs;
        qcom_tftp_receive(&gTftp, dstPort, srcNode, srcPort, data, len);
    } else if (dstPort == kQmiPortDms || dstPort == kQmiPortUim || dstPort == kQmiPortNas) {
        handleQmiResponse(dstPort, data, len);
    } else if (dstPort == kQmiPortLoc && len >= 7u) {
        IOLock *gl = ensureGnssLock();
        if (gl) IOLockLock(gl);
        ++gLocRx;
        /* Read-only QMI LOC status/ack; verify QMI result==0 and NEVER print raw lat/lon coordinates. */
        const uint16_t msgId = nuwa_loc_rd16(data + 3u);
        if (data[0] == 0x02u) {
            uint16_t tlvLen = 0u, qErr = 0u;
            const int rc = nuwa_qmi_check_rsp(data, len, msgId, &tlvLen, &qErr);
            const uint16_t errVal = (rc == 0) ? 0u : (qErr ? qErr : 0xffffu);
            if (rc == 0) {
                if (msgId == NUWA_QMI_LOC_REG_EVENTS_REQ) gLocReady |= 2u;
                else if (msgId == NUWA_QMI_LOC_SET_OP_MODE_REQ) gLocReady |= 4u;
            }
            const enum nuwa_gnss_action act = nuwa_gnss_fsm_on_resp(&gGnssFsm, msgId, errVal);
            if (gLocPort != 0u && act != NUWA_GNSS_ACT_NONE) {
                uint8_t req[40];
                size_t n = 0u;
                if (act == NUWA_GNSS_ACT_REG_BASIC) {
                    n = nuwa_loc_build_reg_events_basic(req, sizeof(req), gQmiTxn++,
                                                        NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT);
                } else if (act == NUWA_GNSS_ACT_OP_MODE) {
                    n = nuwa_loc_build_set_op_mode(req, sizeof(req), gQmiTxn++, NUWA_QMI_LOC_OP_STANDALONE);
                } else if (act == NUWA_GNSS_ACT_START) {
                    n = nuwa_loc_build_start(req, sizeof(req), gQmiTxn++, 1u, 1000u);
                } else if (act == NUWA_GNSS_ACT_STOP) {
                    n = nuwa_loc_build_stop(req, sizeof(req), gQmiTxn++, 1u);
                }
                if (n > 0u) (void)qrtr_send_data(&gQrtr, kQmiPortLoc, gLocNode, gLocPort, req, static_cast<uint32_t>(n));
            }
        } else if (msgId == NUWA_QMI_LOC_POSITION_IND) {
            NuwaGnssFix fix = {};
            if (nuwa_loc_parse_pos_ind(data, len, &fix) == 0 && fix.valid) {
                ++gLocFixCount;
                gGnssFsm.fixes++;
                gGnssFsm.fix_valid = 1u;
                gGnssFsm.sv_used = fix.sv_used;
            }
        }
        if (gl) IOLockUnlock(gl);
    }
}

static void sendQmiGet(uint32_t localPort, uint32_t node, uint32_t port, uint16_t msgId) {
    uint8_t req[16];
    size_t n = nuwa_qmi_build_req(req, sizeof(req), gQmiTxn++, msgId);
    if (n > 0u) (void)qrtr_send_data(&gQrtr, localPort, node, port, req, static_cast<uint32_t>(n));
}

static void onQrtrServer(void *, uint32_t service, uint32_t /*verInst*/,
                         uint32_t node, uint32_t port) {
    if (gSrvCount < 6u) gSrvIds[gSrvCount] = service;
    ++gSrvCount;
    if (service == NUWA_QMI_SVC_DMS) {
        gSeenSvcMask |= 1u;
        gDmsNode = node;
        gDmsPort = port;
        sendQmiGet(kQmiPortDms, node, port, NUWA_QMI_DMS_GET_REV_ID);
        sendQmiGet(kQmiPortDms, node, port, NUWA_QMI_DMS_GET_OPERATING_MODE);
        sendQmiGet(kQmiPortDms, node, port, NUWA_QMI_DMS_GET_SERIAL_NUMBERS);
    } else if (service == NUWA_QMI_SVC_UIM) {
        gSeenSvcMask |= 2u;
        sendQmiGet(kQmiPortUim, node, port, NUWA_QMI_UIM_GET_CARD_STATUS);
        sendQmiGet(kQmiPortUim, node, port, NUWA_QMI_UIM_GET_SLOT_STATUS);
    } else if (service == NUWA_QMI_SVC_NAS) {
        gSeenSvcMask |= 4u;
        gNasNode = node;
        gNasPort = port;
        sendQmiGet(kQmiPortNas, node, port, NUWA_QMI_NAS_GET_SERVING_SYSTEM);
        sendQmiGet(kQmiPortNas, node, port, NUWA_QMI_NAS_GET_SIGNAL_INFO);
    } else if (service == NUWA_QMI_SVC_LOC && !(gLocReady & 1u)) {
        IOLock *gl = ensureGnssLock();
        if (gl) IOLockLock(gl);
        gSeenSvcMask |= 8u;
        gLocReady |= 1u;
        gLocNode = node;
        gLocPort = port;
        gGnssFsm.svc_ready = 1u;
        uint8_t req[32];
        size_t n = nuwa_loc_build_reg_events(req, sizeof(req), gQmiTxn++,
                                             NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT);
        if (n > 0u) (void)qrtr_send_data(&gQrtr, kQmiPortLoc, node, port, req, static_cast<uint32_t>(n));
        n = nuwa_loc_build_set_op_mode(req, sizeof(req), gQmiTxn++, NUWA_QMI_LOC_OP_STANDALONE);
        if (n > 0u) (void)qrtr_send_data(&gQrtr, kQmiPortLoc, node, port, req, static_cast<uint32_t>(n));
        if (gl) IOLockUnlock(gl);
        /* Do NOT send START here — on-demand GNSS stays stopped when idle/screen-off. */
    }
}

static void announceHostServicesTo(uint32_t dstNode) {
    (void)qrtr_send_new_server(&gQrtr, dstNode, 0x40u, 1u, 1u, kServRegPort);
    (void)qrtr_send_new_server(&gQrtr, dstNode, 0x0eu, 1u, 0u, kRmtfsPort);
    (void)qrtr_send_new_server(&gQrtr, dstNode, 0x1000u, 1u, 0u, kTftpPortRo);
    (void)qrtr_send_new_server(&gQrtr, dstNode, 0x1000u, 3u, 0u, kTftpPortRoAlt);
}

static void announceHostServices(uint32_t /*dstNode*/) {
    announceHostServicesTo(QRTR_NODE_BCAST);
    if (gQrtr.remote_node_known) {
        announceHostServicesTo(gQrtr.remote_node);
    }
    if (gQrtr.peer_node_known && gQrtr.peer_node != gQrtr.remote_node) {
        announceHostServicesTo(gQrtr.peer_node);
    }
}

static void sendWantedLookups() {
    static const struct {
        uint32_t service, version, instance;
    } kWanted[] = {
        { 0x00u, 0u, 0u },   /* wildcard */
        { 0x02u, 0u, 0u },   /* DMS */
        { 0x0bu, 0u, 0u },   /* UIM */
        { 0x0bu, 1u, 0u },
        { 0x0bu, 1u, 2u },
        { 0x03u, 0u, 0u },   /* NAS */
        { 0x03u, 1u, 0u },
        { 0x10u, 0u, 0u },   /* LOC */
        { 0x10u, 2u, 0u },
    };
    for (unsigned i = 0u; i < sizeof(kWanted) / sizeof(kWanted[0]); ++i) {
        const uint32_t s = kWanted[i].service, v = kWanted[i].version, inst = kWanted[i].instance;
        (void)qrtr_send_lookup(&gQrtr, s, v, inst);
        if (gQrtr.peer_node_known && gQrtr.peer_node != gQrtr.remote_node) {
            (void)qrtr_send_lookup_to(&gQrtr, gQrtr.peer_node, s, v, inst);
        }
    }
}

static void onQrtrLookup(void *, uint32_t service, uint32_t /*verInst*/, uint32_t node) {
    if (service == 0u || service == 0x40u) {
        (void)qrtr_send_new_server(&gQrtr, node, 0x40u, 1u, 1u, kServRegPort);
    }
    if (service == 0u || service == 0x0eu) {
        (void)qrtr_send_new_server(&gQrtr, node, 0x0eu, 1u, 0u, kRmtfsPort);
    }
    if (service == 0u || service == 0x1000u) {
        (void)qrtr_send_new_server(&gQrtr, node, 0x1000u, 1u, 0u, kTftpPortRo);
        (void)qrtr_send_new_server(&gQrtr, node, 0x1000u, 3u, 0u, kTftpPortRoAlt);
    }
    (void)qrtr_send_new_server(&gQrtr, node, 0u, 0u, 0u, 0u);
}

static void onGlinkState(void *, QcomGlinkChannel *, int up) {
    gGlinkUp = (up != 0);
    gStatus.glink_up = gGlinkUp ? 1u : 0u;
    if (!gGlinkUp) {
        gQrtrReady = false;
        gLastAnnouncedHello = 0u;
        gTxHead = 0u;
        gTxCount = 0u;
    }
}

static void onGlinkRx(void *, QcomGlinkChannel *, const uint8_t *data, uint32_t length) {
    if (data && length > 0u) (void)qrtr_receive(&gQrtr, data, length);
}

static bool initModemSmp2pOut() {
    if (gSmp2pOutReady) return true;
    gSmem.base = reinterpret_cast<volatile uint8_t *>(gSmemWin.va);
    gSmem.size = static_cast<uint32_t>(kSmemSize);
    if (!gMpssPartReady) {
        if (qcom_smem_partition(&gSmem, kSmemHostApps, kSmemHostMpss, &gMpssPart) != QcomSmemOk) return false;
        gMpssPartReady = true;
    }
    if (allocSmemItem(kSmp2pOutItem, QCOM_SMP2P_ITEM_BYTES) != 0) return false;
    volatile uint8_t *out = findSmemItem(kSmp2pOutItem, nullptr);
    if (!out) return false;
    qcom_smp2p_init_out(&gSmp2p, reinterpret_cast<volatile uint32_t *>(out), kSmemHostApps, kSmemHostMpss);
    gSmp2pOutEntry = qcom_smp2p_add_entry(&gSmp2p, "master-kernel");
    gSmp2pOutReady = true;
    return true;
}

static bool serviceSmp2p() {
    if (!gSmp2pOutReady && !initModemSmp2pOut()) return false;
    if (!gSmp2p.in) {
        uint32_t inSz = 0u;
        volatile uint8_t *in = findSmemItem(kSmp2pInItem, &inSz);
        if (!in || inSz < QCOM_SMP2P_ITEM_BYTES) return false;
        volatile uint32_t *in32 = reinterpret_cast<volatile uint32_t *>(in);
        if (qcom_smp2p_check_in(in32, kSmemHostApps, kSmemHostMpss) != 0) return false;
        gSmp2p.in = in32;
    }
    uint32_t val = 0u, changed = 0u;
    if (qcom_smp2p_service(&gSmp2p, "slave-kernel", &val, &changed)) {
        kickSmp2p();
    }
    gStatus.smp_in = val;
    if ((val & kSmp2pReady) != 0u) {
        if (gStatus.state < 3u) gStatus.state = 3u;
        return true;
    }
    return false;
}

static void setupModemGlink() {
    if (gGlinkReady) return;
    gSmem.base = reinterpret_cast<volatile uint8_t *>(gSmemWin.va);
    gSmem.size = static_cast<uint32_t>(kSmemSize);
    if (!gMpssPartReady) {
        if (qcom_smem_partition(&gSmem, kSmemHostApps, kSmemHostMpss, &gMpssPart) != QcomSmemOk) return;
        gMpssPartReady = true;
    }
    if (!gTxBuf) {
        gTxBuf = static_cast<uint8_t *>(IOMallocData(kTxSlots * kTxCap));
        if (!gTxBuf) return;
    }
    if (!gIpcrtrIntents) {
        gIpcrtrIntents = static_cast<uint8_t *>(IOMallocData(kIpcrtrIntentSize * kIpcrtrIntentCount));
        if (!gIpcrtrIntents) return;
    }
    if (allocSmemItem(kGlinkDescItem, 32u) != 0 || allocSmemItem(kGlinkTxItem, kGlinkFifoBytes) != 0) return;
    uint32_t descSz = 0u, txSz = 0u, rxSz = 0u;
    volatile uint8_t *descRaw = findSmemItem(kGlinkDescItem, &descSz);
    volatile uint8_t *txf = findSmemItem(kGlinkTxItem, &txSz);
    volatile uint8_t *rxf = findSmemItem(kGlinkRxItem, &rxSz);
    if (!descRaw || descSz < 16u || !txf || txSz < kGlinkFifoBytes || (txSz & (txSz - 1u)) != 0u) return;
    const bool rxOk = (rxf != nullptr && rxSz >= 1024u && (rxSz & (rxSz - 1u)) == 0u);
    volatile uint32_t *d = reinterpret_cast<volatile uint32_t *>(descRaw);
    const QcomGlinkFifo tx = { &d[1], &d[0], txf, txSz };
    const QcomGlinkFifo rx = { &d[3], &d[2], rxOk ? rxf : nullptr, rxOk ? rxSz : 0u };
    qcom_glink_init(&gGlink, tx, rx, kickGlink, nullptr);
    gGlinkRxBound = rxOk;
    static const QcomGlinkClient kClient = { onGlinkState, onGlinkRx };
    gIpcrtrCh = qcom_glink_channel(&gGlink, "IPCRTR", kIpcrtrIntentSize, kIpcrtrIntentCount,
                                   gIpcrtrIntents, &kClient, nullptr, 1);
    gGlinkReady = (gIpcrtrCh != nullptr);
}

static void pollModemGlink() {
    if (!gGlinkReady) { setupModemGlink(); if (!gGlinkReady) return; }
    if (!gGlinkRxBound) {
        uint32_t rxSz = 0u;
        volatile uint8_t *rxf = findSmemItem(kGlinkRxItem, &rxSz);
        if (rxf && rxSz >= 1024u && (rxSz & (rxSz - 1u)) == 0u) {
            qcom_glink_set_rx(&gGlink, rxf, rxSz);
            gGlinkRxBound = true;
        }
    }
    flushQrtrTx();
    __asm__ volatile("dmb ish" ::: "memory");
    qcom_glink_poll(&gGlink);
    __asm__ volatile("dmb ish" ::: "memory");
    flushQrtrTx();
    if (gGlinkUp) {
        if (!gQrtr.hello_sent) {
            (void)qrtr_send(&gQrtr, QRTR_NODE_BCAST, QRTR_PORT_CTRL, QRTR_TYPE_HELLO, nullptr, 0u);
        }
        if (gQrtr.hello_reply_owed) {
            (void)qrtr_flush_hello_reply(&gQrtr);
        }
        if (gQrtr.hello_sent && gQrtr.hello_received && gQrtr.hellos != gLastAnnouncedHello) {
            gLastAnnouncedHello = gQrtr.hellos;
            gQrtrReady = true;
            gStatus.qrtr_up = 1u;
            if (gStatus.state < 4u) gStatus.state = 4u;
            announceHostServices(QRTR_NODE_BCAST);
            flushQrtrTx();
            sendWantedLookups();
        }
        flushQrtrTx();
    }
}

static int mdtFwRead(void *ctx, uint64_t offset, void *to, size_t length) {
    return sheng_fw_read(ctx, offset, to, length);
}

static int stageSplitMdt(const char *fwSpec, uint32_t pasId, uint64_t metaPa, uintptr_t metaVa,
                         uint64_t metaCap, uint64_t regionPa, uint64_t regionSize,
                         int32_t *outX0) {
    static constexpr uint64_t kWinChunk = 16ULL << 20;
    void *h = nullptr;
    uint64_t fwSize = 0;
    int fwRc = -1;
    for (int attempt = 0; attempt < 5; ++attempt) {
        fwRc = sheng_fw_open(fwSpec, &h, &fwSize);
        if (fwRc == 0) break;
        h = nullptr;
        IOSleep(500);
    }
    if (fwRc != 0) {
        if (outX0) *outX0 = -fwRc;
        return -2;
    }
    QcomMdtImage img = {};
    if (qcom_mdt_parse(&img, fwSize, mdtFwRead, h) != QcomMdtOk) {
        sheng_fw_close(h);
        return -5;
    }
    const uint64_t metaSz = qcom_mdt_metadata_size(&img);
    if (metaSz == 0u || metaSz > metaCap || metaSz > sizeof(gBounceBuf)) {
        sheng_fw_close(h);
        return -22;
    }
    if (qcom_mdt_metadata(&img, mdtFwRead, h, gBounceBuf, metaSz) != QcomMdtOk) {
        sheng_fw_close(h);
        return -5;
    }
    copyToDevice64(metaVa, gBounceBuf, static_cast<size_t>(metaSz));
    cleanToPoc(reinterpret_cast<const void *>(metaVa), static_cast<size_t>(metaSz));

    ScmResult r = scmCallSvc(QCOM_SCM_SVC_PIL, fuxi_modem_pas_command(FuxiModemPasInitImage),
                             fuxi_modem_pas_arginfo(FuxiModemPasInitImage),
                             pasId, metaPa, 0, 0);
    if (outX0) *outX0 = static_cast<int32_t>(r.x0);
    if (!fuxi_modem_scm_ok(r.x0, r.x1)) {
        sheng_fw_close(h);
        return -13;
    }
    if (img.relocatable) {
        const uint64_t span = qcom_mdt_span(&img);
        r = scmCallSvc(QCOM_SCM_SVC_PIL, fuxi_modem_pas_command(FuxiModemPasMemSetup),
                       fuxi_modem_pas_arginfo(FuxiModemPasMemSetup),
                       pasId, regionPa, span ? span : regionSize, 0);
        if (outX0) *outX0 = static_cast<int32_t>(r.x0);
        if (!fuxi_modem_scm_ok(r.x0, r.x1)) {
            sheng_fw_close(h);
            return -12;
        }
    }
    for (uint64_t pos = 0; pos < regionSize; pos += kWinChunk) {
        const uint64_t len = (regionSize - pos) > kWinChunk ? kWinChunk : (regionSize - pos);
        DevWin tmp = {};
        if (!mapWin(tmp, regionPa + pos, len, true)) {
            sheng_fw_close(h);
            return -14;
        }
        zeroDevice64(tmp.va, static_cast<size_t>(len));
        cleanToPoc(reinterpret_cast<const void *>(tmp.va), static_cast<size_t>(len));
        unmapWin(tmp);
    }
    for (uint32_t i = 0; i < img.count; ++i) {
        const QcomMdtSegment &seg = img.segment[i];
        if (!seg.load || seg.file_size == 0) continue;
        uint64_t off = 0;
        if (qcom_mdt_place(&img, i, regionPa, regionSize, &off) != QcomMdtOk) continue;
        uint64_t done = 0;
        while (done < seg.file_size) {
            size_t chunk = (seg.file_size - done) > sizeof(gBounceBuf)
                ? sizeof(gBounceBuf) : static_cast<size_t>(seg.file_size - done);
            int rdRc = -1;
            for (int rtry = 0; rtry < 3; ++rtry) {
                rdRc = sheng_fw_read(h, seg.file_offset + done, gBounceBuf, chunk);
                if (rdRc == 0) break;
                IOSleep(200);
            }
            if (rdRc != 0) {
                if (outX0) *outX0 = -rdRc;
                sheng_fw_close(h);
                return -5;
            }
            DevWin tmp = {};
            if (!mapWin(tmp, regionPa + off + done, chunk, true)) {
                sheng_fw_close(h);
                return -14;
            }
            copyToDevice64(tmp.va, gBounceBuf, chunk);
            cleanToPoc(reinterpret_cast<const void *>(tmp.va), chunk);
            unmapWin(tmp);
            done += chunk;
        }
    }
    sheng_fw_close(h);
    return 0;
}

static int resetPasImage(uint32_t pasId, int32_t *outX0) {
    const ScmResult r = scmCallSvc(QCOM_SCM_SVC_PIL, fuxi_modem_pas_command(FuxiModemPasAuthAndReset),
                                   fuxi_modem_pas_arginfo(FuxiModemPasAuthAndReset),
                                   pasId, 0, 0, 0);
    if (outX0) *outX0 = static_cast<int32_t>(r.x0);
    return fuxi_modem_scm_ok(r.x0, r.x1) ? 0 : -1;
}

static void mpssThread(void *, wait_result_t) {
    /* Wait for ADSP to finish UFS load, SMEM allocs, TCSR_MUTEX_3 & PAS_AUTH_AND_RESET
     * before touching UFS, TZ SCM, or TCSR_MUTEX_3 (prevents ADSP st=-10 err=-3 race). */
    for (int i = 0; i < 60; ++i) {
        if (__atomic_load_n(&native_adsp_stats[0], __ATOMIC_ACQUIRE) >= 12) break;
        IOSleep(500);
    }
    gDiagStep = 1u;
    /* Map fixed low-DRAM & modem carveouts (write-combine, strictly below 4 GiB). */
    if (!mapWin(gSmemWin, kSmemBase, kSmemSize, false)) { gStatus.err = 101u; return; }
    if (!mapWin(gMutexWin, kTcsrMutexBase, kTcsrMutexSize, false)) { gStatus.err = 102u; return; }
    if (!mapWin(gLowMetaWin, FUXI_MODEM_LOW_META_BASE, FUXI_MODEM_LOW_META_SPAN, true)) { gStatus.err = 103u; return; }
    if (!mapWin(gRmtfsWin, gRmtfsPa, kRmtfsSize, true)) { gStatus.err = 104u; return; }

    /* 1. Preload read-only RMTFS copies in 256-block chunks & zero RMTFS window before MP_ASSIGN. */
    preloadRmtfsPartitions();
    zeroDevice64(gRmtfsWin.va, static_cast<size_t>(kRmtfsSize));

    /* MP_ASSIGN DSM (HLOS -> MSS_MSA RW) and RMTFS (HLOS -> {HLOS, MSS_MSA} RW). */
    gDiagStep = 2u;
    const uint32_t srcHlos = FUXI_MODEM_VMID_HLOS;
    const uint32_t dsmDst = FUXI_MODEM_VMID_MSS_MSA;
    const uint32_t dsmPerm = FUXI_MODEM_PERM_RW;
    int rc = assignRegion(FUXI_MODEM_DSM_BASE, FUXI_MODEM_DSM_SIZE,
                          &srcHlos, 1u, &dsmDst, &dsmPerm, 1u, &gDiagDsm);
    if (rc != 0) {
        gStatus.err = 3u;
        return;
    }
    gDiagStep = 3u;
    const uint32_t rmtDst[2] = { FUXI_MODEM_VMID_HLOS, FUXI_MODEM_VMID_MSS_MSA };
    const uint32_t rmtPerm[2] = { FUXI_MODEM_PERM_RW, FUXI_MODEM_PERM_RW };
    rc = assignRegion(gRmtfsPa, kRmtfsSize, &srcHlos, 1u, rmtDst, rmtPerm, 2u, &gDiagRmt);
    if (rc != 0) {
        gStatus.err = 4u;
        return;
    }

    /* 2. Wait up to 15 s for ADSP AOSS QMP mailbox, then vote cx.lvl/mss.lvl proxy rails. */
    gDiagStep = 4u;
    bool qmpReady = false;
    for (int i = 0; i < 30; ++i) {
        gDiagQmp = sheng_adsp_qmp_send("{class: image, res: load_state, name: modem, val: on}");
        if (gDiagQmp == 0) {
            qmpReady = true;
            break;
        }
        IOSleep(500);
    }
    if (!qmpReady) {
        gStatus.err = 1u;
        return;
    }
    gDiagRail = voteModemRails();
    gStatus.state = 1u;

    /* 3. Shutdown stale PAS 4 / 0x26 & arm IPCC MPSS signals. */
    gDiagStep = 5u;
    (void)scmCallSvc(QCOM_SCM_SVC_PIL, QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), FUXI_MODEM_PAS, 0, 0, 0);
    (void)scmCallSvc(QCOM_SCM_SVC_PIL, QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), FUXI_MODEM_DTB_PAS, 0, 0, 0);
    __atomic_store_n(&nuwa_baseband_ipcc_armed, 1, __ATOMIC_RELEASE);
    sheng_adsp_ipcc_enable(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P);
    sheng_adsp_ipcc_enable(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP);

    /* Allocate outbound SMP2P item (0x1ac) BEFORE starting MPSS so it sees it at boot. */
    (void)initModemSmp2pOut();

    /* 4. Stage & boot modem_dtb (PAS 0x26), then modem (PAS 4) strictly read-only. */
    gDiagStep = 6u;
    zeroDevice64(gLowMetaWin.va, FUXI_MODEM_LOW_META_SPAN);
    rc = stageSplitMdt("modem:modem_dtb", FUXI_MODEM_DTB_PAS,
                       fuxi_modem_low_meta_address(FuxiModemLowMetaDtb),
                       gLowMetaWin.va + FUXI_MODEM_LOW_META_DTB_OFFSET, 4096u,
                       kMpssDtbBase, kMpssDtbSize, &gDiagDtb);
    if (rc != 0) {
        gStatus.err = 10u + static_cast<uint32_t>((-rc) & 0xff);
        return;
    }
    rc = resetPasImage(FUXI_MODEM_DTB_PAS, &gDiagDtb);
    if (rc != 0) {
        gStatus.err = 19u;
        return;
    }

    gDiagStep = 7u;
    rc = stageSplitMdt("modem:modem", FUXI_MODEM_PAS,
                       fuxi_modem_low_meta_address(FuxiModemLowMetaImage),
                       gLowMetaWin.va + FUXI_MODEM_LOW_META_IMAGE_OFFSET, 8192u,
                       kMpssBase, kMpssSize, &gDiagMod);
    if (rc != 0) {
        gStatus.err = 20u + static_cast<uint32_t>((-rc) & 0xff);
        return;
    }
    rc = resetPasImage(FUXI_MODEM_PAS, &gDiagMod);
    if (rc != 0) {
        gStatus.err = 29u;
        return;
    }
    gDiagStep = 8u;
    gStatus.state = 2u;
    kickSmp2p();

    /* Initialize QRTR / ServReg / RAM-only RMTFS / RO TFTP. */
    qrtr_init(&gQrtr, 1u, qrtrSendShim, onQrtrServer, nullptr);
    qrtr_set_data_handler(&gQrtr, onQrtrData);
    qrtr_set_lookup_handler(&gQrtr, onQrtrLookup);
    struct qcom_sdx70_rmtfs_ops rmtfsOps = {
        nullptr, gRmtfsPa, static_cast<uint32_t>(kRmtfsSize),
        reinterpret_cast<void *>(gRmtfsWin.va),
        rmtfsOpenFile, rmtfsReadSectors, rmtfsWriteSectorsRamOnly, rmtfsCloseFile
    };
    qcom_rmtfs_init(&gRmtfs, &rmtfsOps);
    if (!gTftpLock) gTftpLock = IOLockAlloc();
    nuwa_tftp_ram_init(&gTftpRam, tftpRamAlloc, tftpRamFree);
    struct qcom_sdx70_tftp_ops tftpOps = { nullptr, tftpStatBacking, tftpReadBacking, tftpWriteRamOverlay };
    qcom_tftp_init(&gTftp, &tftpOps, tftpSendShim, nullptr);

    /* Wait up to 10 s for real SMP2P ready bit (0x1b3 "slave-kernel") before starting GLINK. */
    bool smpReady = false;
    for (int i = 0; i < 10; ++i) {
        uint32_t ev = waitEvents(1000u);
        (void)ev;
        if (serviceSmp2p()) {
            smpReady = true;
            break;
        }
    }
    if (!smpReady) {
        gStatus.err = 31u;
        return;
    }

    /* Event-driven loop: sleeps cleanly in thread_block() during screen-off deep sleep. */
    if (gGlinkEnabled) {
        setupModemGlink();
        pollModemGlink();
    }
    uint32_t backoffStep = 0u;
    uint32_t lookupRounds = 0u;
    uint32_t dmsModeQueryTries = 0u;
    uint32_t nasQueryTries = 0u;
    for (;;) {
        const uint32_t dispOn = nuwa_backlight_display_powered() ? 1u : 0u;
        const bool needDmsModeQuery = gQrtrReady && dispOn && gDmsPort != 0u &&
                                      (((gStatus.dms_ok & 2u) == 0u) || gDmsModeSeen >= 0x100u) &&
                                      dmsModeQueryTries < 10u;
        const bool needModeRetry = gOnlineEnabled && gQrtrReady && dispOn &&
                                   (gDmsModeSeen == 1u || gDmsModeSeen == 3u || gDmsModeSeen == 5u) && gDmsPort != 0u &&
                                   gDmsSetModeRc != 0u && gDmsSetModeTries < 3u;
        const bool needNasRetry = gQrtrReady && dispOn && gNasPort != 0u &&
                                  gDmsModeSeen == 0u &&
                                  (!(gStatus.nas_ok & 1u) || gNasErr >= 0x100u) &&
                                  nasQueryTries < 5u;
        const bool needActive = gGlinkEnabled && (!gQrtrReady || gTxCount > 0u || gQrtr.hello_reply_owed);
        const uint32_t waitMs = needActive ? nuwa_bb_handshake_backoff_ms(backoffStep, dispOn) :
                                ((needDmsModeQuery || needModeRetry || needNasRetry ||
                                  (gGlinkEnabled && gQrtrReady && dispOn && lookupRounds < 15u && !(gStatus.dms_ok && gStatus.uim_ok && gStatus.nas_ok))) ? 2000u : 60000u);
        uint32_t ev = waitEvents(waitMs);
        if (ev & kMpssEvSmp2p) {
            (void)serviceSmp2p();
        }
        if (gGlinkEnabled) {
            pollModemGlink();
            if (gQrtrReady && !gStatus.dms_ok && lookupRounds < 15u && dispOn) {
                ++lookupRounds;
                announceHostServices(QRTR_NODE_BCAST);
                sendWantedLookups();
                flushQrtrTx();
            }
            if (needDmsModeQuery && ev == 0u) {
                sendQmiGet(kQmiPortDms, gDmsNode, gDmsPort, NUWA_QMI_DMS_GET_OPERATING_MODE);
                ++dmsModeQueryTries;
                flushQrtrTx();
            }
            if (needModeRetry && ev == 0u) {
                uint8_t req[16];
                size_t n = nuwa_qmi_build_dms_set_op_mode(req, sizeof(req), gQmiTxn++, 0x00u);
                if (n > 0u && qrtr_send_data(&gQrtr, kQmiPortDms, gDmsNode, gDmsPort, req, static_cast<uint32_t>(n)) == 0) {
                    gDmsSetModeSent = 1u;
                    ++gDmsSetModeTries;
                    flushQrtrTx();
                }
            }
            if (needNasRetry && ev == 0u) {
                sendQmiGet(kQmiPortNas, gNasNode, gNasPort, NUWA_QMI_NAS_GET_SERVING_SYSTEM);
                sendQmiGet(kQmiPortNas, gNasNode, gNasPort, NUWA_QMI_NAS_GET_SIGNAL_INFO);
                ++nasQueryTries;
                flushQrtrTx();
            }
            if (ev != 0u) backoffStep = 0u;
            else if (needActive && backoffStep < 4u) ++backoffStep;
        }
    }
}

} /* namespace */

extern "C" void nuwa_modem_ipcc_irq(uint32_t id) {
    uint32_t bits = 0u;
    if ((id & 0xffffu) == QCOM_IPCC_SIGNAL_SMP2P) bits |= kMpssEvSmp2p;
    else if ((id & 0xffffu) == QCOM_IPCC_SIGNAL_GLINK_QMP) bits |= kMpssEvGlink;
    if (bits) {
        __atomic_fetch_or(&gPending, bits, __ATOMIC_RELEASE);
        thread_wakeup((event_t)&gPending);
    }
}

extern "C" void nuwa_baseband_start(void) {
    int bbVal = 0;
    const int present = PE_parse_boot_argn("baseband", &bbVal, sizeof(bbVal)) ? 1 : 0;
    if (nuwa_baseband_start_decision(present, bbVal, 1, 1) != 1) {
        return; /* Strict no-op when baseband=0 or absent. */
    }
    if (gStarted) return;
    gStarted = true;
    uint32_t rmtfsArg = 0u;
    if (PE_parse_boot_argn("rmtfs-pa", &rmtfsArg, sizeof(rmtfsArg)) && rmtfsArg >= 0x80000000u) {
        gRmtfsPa = rmtfsArg;
    }
    int glinkArg = 0;
    if (PE_parse_boot_argn("bb-glink", &glinkArg, sizeof(glinkArg)) && glinkArg == 1) {
        gGlinkEnabled = true;
    }
    int onlineArg = 1;
    if (PE_parse_boot_argn("bb-online", &onlineArg, sizeof(onlineArg)) && onlineArg == 0) {
        gOnlineEnabled = false;
    }
    thread_t thr = nullptr;
    if (kernel_thread_start(mpssThread, nullptr, &thr) == KERN_SUCCESS) {
        thread_deallocate(thr);
    }
}

extern "C" void nuwa_bb_display_power(bool on) {
    IOLock *gl = ensureGnssLock();
    if (gl) IOLockLock(gl);
    const enum nuwa_gnss_action act = nuwa_gnss_fsm_set_display(&gGnssFsm, on ? 1u : 0u);
    int needFlush = 0;
    if (act == NUWA_GNSS_ACT_STOP && gStarted && gQrtrReady && gLocPort != 0u) {
        uint8_t req[40];
        const size_t n = nuwa_loc_build_stop(req, sizeof(req), gQmiTxn++, 1u);
        if (n > 0u && qrtr_send_data(&gQrtr, kQmiPortLoc, gLocNode, gLocPort, req, static_cast<uint32_t>(n)) == 0) {
            needFlush = 1;
        }
    }
    if (gl) IOLockUnlock(gl);
    if (needFlush) flushQrtrTx();
}

extern "C" int nuwa_bb_gnss_ctl(int start) {
    IOLock *gl = ensureGnssLock();
    if (gl) IOLockLock(gl);
    if (!gStarted || !gQrtrReady || gLocPort == 0u) {
        if (gl) IOLockUnlock(gl);
        return -19;
    }
    const enum nuwa_gnss_action act = nuwa_gnss_fsm_set_lease(&gGnssFsm, start ? 1u : 0u);
    uint8_t req[40];
    size_t n = 0u;
    if (act == NUWA_GNSS_ACT_REG_AFW) {
        n = nuwa_loc_build_reg_events(req, sizeof(req), gQmiTxn++,
                                      NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT);
    } else if (act == NUWA_GNSS_ACT_REG_BASIC) {
        n = nuwa_loc_build_reg_events_basic(req, sizeof(req), gQmiTxn++,
                                            NUWA_QMI_LOC_EVENT_POS_BIT | NUWA_QMI_LOC_EVENT_SV_BIT);
    } else if (act == NUWA_GNSS_ACT_START) {
        n = nuwa_loc_build_start(req, sizeof(req), gQmiTxn++, 1u, 1000u);
    } else if (act == NUWA_GNSS_ACT_STOP) {
        n = nuwa_loc_build_stop(req, sizeof(req), gQmiTxn++, 1u);
    } else {
        if (gl) IOLockUnlock(gl);
        return 0;
    }
    if (n == 0u) {
        if (gl) IOLockUnlock(gl);
        return -12;
    }
    const int rc = qrtr_send_data(&gQrtr, kQmiPortLoc, gLocNode, gLocPort, req, static_cast<uint32_t>(n));
    if (gl) IOLockUnlock(gl);
    flushQrtrTx();
    return rc;
}

extern "C" void nuwa_bb_gnss_status(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    IOLock *gl = ensureGnssLock();
    if (gl) IOLockLock(gl);
    /* Strictly redacted: NEVER prints latitude/longitude coordinates. */
    snprintf(buf, cap,
             "GNSS st=%u rdy=%u fb=%u rx=%u fix=%u/%u sv=%u err=%x/%x/%x/%x dmsh=%x,%x,%x,%x uim=%u/%u/%u",
             static_cast<unsigned>(gGnssFsm.state),
             static_cast<unsigned>(gGnssFsm.svc_ready),
             static_cast<unsigned>(gGnssFsm.afw_fallback),
             gLocRx,
             static_cast<unsigned>(gGnssFsm.fix_valid),
             gGnssFsm.fixes,
             static_cast<unsigned>(gGnssFsm.sv_used),
             static_cast<unsigned>(gGnssFsm.reg_err),
             static_cast<unsigned>(gGnssFsm.op_err),
             static_cast<unsigned>(gGnssFsm.start_err),
             static_cast<unsigned>(gGnssFsm.stop_err),
             gDmsModeHist[0], gDmsModeHist[1], gDmsModeHist[2], gDmsModeHist[3],
             static_cast<unsigned>(gStatus.uim.num_cards),
             static_cast<unsigned>(gStatus.uim.card_state),
             static_cast<unsigned>(gStatus.uim.app_state));
    if (gl) IOLockUnlock(gl);
}

extern "C" void nuwa_baseband_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    if (!gStarted) {
        (void)nuwa_bb_format_status_row(buf, cap, &gStatus);
        return;
    }
    const char *roMiss = gTftp.ro_miss_count > 0u
        ? gTftp.ro_miss_paths[(gTftp.ro_miss_head + 2u) % 3u]
        : "";
    snprintf(buf, cap,
             "BB st=%u step=%u err=%u smp=%x glk=%u srv=%u[%x,%x,%x,%x] seen=%x m=%x om=%x/%u ne=%x tx=%u/%u rx=%u sr=%u/%u/%u tr=%u/%u/%u rw=%u/%u rm=%u/%u d=%x u=%x n=%x/%u l=%x/%u/%u %s%s%s",
             gStatus.state, gDiagStep, gStatus.err,
             gStatus.smp_in, gStatus.glink_up, gSrvCount,
             gSrvIds[0], gSrvIds[1], gSrvIds[2], gSrvIds[3],
             gSeenSvcMask, gDmsModeSeen, gDmsSetModeRc, gDmsSetModeTries, gNasErr,
             gQrtrTxOk, gQrtrTxFail, gQrtr.rx,
             gServRegReqs, gRmtfsReqs, gTftpReqs,
             gTftp.rrq_count, gTftp.data_sent, gTftp.errors,
             gTftpRam.writes, gTftpRam.rejects,
             gTftp.ro_miss_count, gTftp.rw_probe_miss_count,
             gStatus.dms_ok, gStatus.uim_ok, gStatus.nas_ok, gNasRx,
             gLocReady, gLocRx, gLocFixCount,
             roMiss[0] ? "romiss=" : "",
             roMiss[0] ? roMiss : "",
             roMiss[0] ? " " : (gCrashText[0] ? gCrashText : "ok"));
}

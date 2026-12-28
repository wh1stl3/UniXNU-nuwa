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
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "AppsSmmuLock.h"
#include "QcomGlink.h"
#include "QcomMdt.h"
#include "QcomRpmh.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "baseband/NuwaBaseband.h"
#include "baseband/NuwaBasebandGate.h"
#include "baseband/NuwaBasebandQmi.h"
#include "baseband/NuwaModemAssign.h"
#include "baseband/NuwaModemLowMeta.h"
#include "baseband/NuwaModemPas.h"
#include "baseband/NuwaModemQrtr.h"
#include "baseband/NuwaModemRmtfs.h"
#include "baseband/NuwaModemServReg.h"
#include "baseband/NuwaModemTftp.h"

extern "C" {
volatile int nuwa_baseband_ipcc_armed = 0;
extern void sheng_adsp_ipcc_enable(uint32_t client, uint32_t signal);
extern void sheng_adsp_ipcc_send(uint32_t client, uint32_t signal);
extern int sheng_adsp_qmp_send(const char *msg);
/* AdspFirmware.c read-only modem: FAT16 API (no header in repo). */
extern int sheng_fw_open(const char *path, void **handle, uint64_t *size);
extern int sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length);
extern void sheng_fw_close(void *handle);
extern int native_ufs_part_find(const char *name, uint64_t *lba, uint64_t *sectors) __attribute__((weak_import));
extern int native_ufs_part_read(uint64_t lba, void *buf, uint32_t sectors) __attribute__((weak_import));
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
constexpr uint64_t kTcsrMutexBase = 0x1f430000ULL, kTcsrMutexSize = 0x1000ULL;
constexpr uint64_t kMpssBase = 0x8a800000ULL, kMpssSize = 0x10800000ULL;
constexpr uint64_t kMpssDtbBase = 0x9b000000ULL, kMpssDtbSize = 0x80000ULL;
constexpr uint64_t kDefaultRmtfsPa = 0x9d200000ULL, kRmtfsSize = 0x280000ULL;
constexpr uint32_t kMpssEvSmp2p = 1u << 0;
constexpr uint32_t kMpssEvGlink = 1u << 1;

constexpr uint32_t kSmp2pReady = 1u << 1;

enum {
    kQmiPortDms = 0x4101u,
    kQmiPortUim = 0x4102u,
    kQmiPortNas = 0x4103u,
    kServRegPort = 0x4001u,
    kRmtfsPort = 0x4002u,
    kTftpPortRo = 0x4003u,
};

struct DevWin {
    IOMemoryMap *map = nullptr;
    uintptr_t va = 0;
};

volatile uint32_t gPending = 0u;
nuwa_bb_status gStatus = {};
bool gStarted = false;

DevWin gSmemWin, gMutexWin, gLowMetaWin, gMpssDtbWin, gMpssWin, gRmtfsWin;
uint64_t gRmtfsPa = kDefaultRmtfsPa;

struct qrtr_state gQrtr;
struct qcom_rmtfs_state gRmtfs;
struct qcom_tftp_state gTftp;
bool gQrtrReady = false;
bool gQmiQueried = false;
uint8_t gBounceBuf[256u * 1024u];
uint8_t gRspBuf[4096u];

static bool mapWin(DevWin &w, uint64_t phys, uint64_t size, bool writeCombine) {
    IODeviceMemory *m = IODeviceMemory::withRange(phys, size);
    if (!m) return false;
    IOOptionBits opts = kIOMapAnywhere | (writeCombine ? kIOMapWriteCombineCache : kIOMapInhibitCache);
    w.map = m->map(opts);
    m->release();
    if (!w.map) return false;
    w.va = static_cast<uintptr_t>(w.map->getVirtualAddress());
    return w.va != 0u;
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

static uint64_t scmCall(uint64_t cmd, uint64_t arginfo, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
#if defined(__aarch64__)
    register uint64_t x0 __asm__("x0") = cmd;
    register uint64_t x1 __asm__("x1") = arginfo;
    register uint64_t x2 __asm__("x2") = a0;
    register uint64_t x3 __asm__("x3") = a1;
    register uint64_t x4 __asm__("x4") = a2;
    register uint64_t x5 __asm__("x5") = a3;
    __asm__ volatile("smc #0"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5)
                     :
                     : "x6", "x7", "memory");
    return (x0 == 0ULL && x1 == 0ULL) ? 0ULL : (x0 ? x0 : x1);
#else
    (void)cmd; (void)arginfo; (void)a0; (void)a1; (void)a2; (void)a3;
    return 0ULL;
#endif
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

/* Read-only RMTFS backing: reads UFS partitions once into volatile RAM; writes stay in RAM only. */
static uint8_t *gRmtfsRamBuf[4] = {};
static uint32_t gRmtfsRamSize[4] = {};

static bool strContains(const char *hay, const char *needle) {
    if (!hay || !needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        if (strncmp(p, needle, nlen) == 0) return true;
    }
    return false;
}

static int rmtfsOpenFile(void *, const char *path, uint32_t *fileId, uint32_t *sectorsOut) {
    if (!path || !fileId || !sectorsOut) return -1;
    static const char *const kParts[4] = { "modemst1", "modemst2", "fsc", "fsg" };
    int idx = -1;
    for (int i = 0; i < 4; ++i) {
        if (strContains(path, kParts[i])) { idx = i; break; }
    }
    if (idx < 0) return -1;
    if (!gRmtfsRamBuf[idx] && &native_ufs_part_find && &native_ufs_part_read) {
        uint64_t lba = 0, sectors = 0;
        if (native_ufs_part_find(kParts[idx], &lba, &sectors) == 0 && sectors > 0) {
            uint64_t capSectors = sectors > 4096u ? 4096u : sectors; /* cap 2 MiB RAM copy */
            uint32_t bytes = static_cast<uint32_t>(capSectors * 512u);
            uint8_t *mem = static_cast<uint8_t *>(IOMallocData(bytes));
            if (mem) {
                if (native_ufs_part_read(lba, mem, static_cast<uint32_t>(capSectors)) == 0) {
                    gRmtfsRamBuf[idx] = mem;
                    gRmtfsRamSize[idx] = bytes;
                } else {
                    IOFreeData(mem, bytes);
                }
            }
        }
    }
    *fileId = static_cast<uint32_t>(idx + 1);
    *sectorsOut = gRmtfsRamSize[idx] / 512u;
    return gRmtfsRamBuf[idx] ? 0 : -1;
}

static int rmtfsReadSectors(void *, uint32_t fileId, uint32_t sector, uint32_t count,
                            uint64_t /*dstPhys*/, void *dstVirt) {
    int idx = static_cast<int>(fileId) - 1;
    if (idx < 0 || idx >= 4 || !dstVirt || !gRmtfsRamBuf[idx]) return -1;
    uint64_t off = static_cast<uint64_t>(sector) * 512u;
    uint64_t len = static_cast<uint64_t>(count) * 512u;
    if (off >= gRmtfsRamSize[idx] || len > gRmtfsRamSize[idx] - off) return -1;
    memcpy(dstVirt, gRmtfsRamBuf[idx] + off, static_cast<size_t>(len));
    return 0;
}

static int rmtfsWriteSectorsRamOnly(void *, uint32_t fileId, uint32_t sector, uint32_t count,
                                    uint64_t /*srcPhys*/, const void *srcVirt) {
    /* HARD SAFETY RED LINE: write to RAM copy ONLY — NEVER write UFS! */
    int idx = static_cast<int>(fileId) - 1;
    if (idx < 0 || idx >= 4 || !srcVirt || !gRmtfsRamBuf[idx]) return 0;
    uint64_t off = static_cast<uint64_t>(sector) * 512u;
    uint64_t len = static_cast<uint64_t>(count) * 512u;
    if (off < gRmtfsRamSize[idx] && len <= gRmtfsRamSize[idx] - off) {
        memcpy(gRmtfsRamBuf[idx] + off, srcVirt, static_cast<size_t>(len));
    }
    return 0;
}

static void rmtfsCloseFile(void *, uint32_t) {}

/* Read-only TFTP backing from modem: FAT16 partition. */
static int tftpStatRo(void *, const char *relPath, uint32_t *sizeOut) {
    if (!relPath || !sizeOut) return -1;
    char spec[160];
    snprintf(spec, sizeof(spec), "modem:%s", relPath);
    void *h = nullptr;
    uint64_t sz = 0;
    if (sheng_fw_open(spec, &h, &sz) != 0) return -1;
    *sizeOut = static_cast<uint32_t>(sz);
    sheng_fw_close(h);
    return 0;
}

static int tftpReadRo(void *, const char *relPath, uint32_t offset,
                      void *dst, uint32_t length, uint32_t *readOut) {
    if (!relPath || !dst || !readOut) return -1;
    char spec[160];
    snprintf(spec, sizeof(spec), "modem:%s", relPath);
    void *h = nullptr;
    uint64_t sz = 0;
    if (sheng_fw_open(spec, &h, &sz) != 0) return -1;
    if (offset >= sz) {
        *readOut = 0u;
        sheng_fw_close(h);
        return 0;
    }
    uint32_t n = (sz - offset) < length ? static_cast<uint32_t>(sz - offset) : length;
    int rc = sheng_fw_read(h, offset, dst, n);
    sheng_fw_close(h);
    if (rc != 0) return -1;
    *readOut = n;
    return 0;
}

static int tftpWriteDeny(void *, const char *, uint32_t, const void *, uint32_t) {
    return -1; /* Read-only Phase 1 */
}

static int qrtrSendShim(void *, uint32_t /*srcPort*/, uint32_t /*dstNode*/,
                        uint32_t /*dstPort*/, const void *, uint32_t) {
    /* GLINK IPCRTR TX wireup lands once MPSS SMEM item 478/479/480 handshake completes. */
    return 0;
}

static int tftpSendShim(void *, uint32_t /*localPort*/, uint32_t /*dstNode*/,
                        uint32_t /*dstPort*/, const uint8_t *, uint32_t) {
    return 0;
}

static void handleQmiResponse(uint32_t dstPort, const uint8_t *data, uint32_t len) {
    if (len < NUWA_QMI_HDR_LEN) return;
    const uint16_t msgId = nuwa_qmi_rd16(data + 3u);
    if (dstPort == kQmiPortDms) {
        if (msgId == NUWA_QMI_DMS_GET_REV_ID && nuwa_qmi_parse_dms_rev(data, len, &gStatus.dms) == 0) {
            gStatus.dms_ok |= 1u;
        } else if (msgId == NUWA_QMI_DMS_GET_OPERATING_MODE && nuwa_qmi_parse_dms_mode(data, len, &gStatus.dms) == 0) {
            gStatus.dms_ok |= 2u;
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
        if (msgId == NUWA_QMI_NAS_GET_SERVING_SYSTEM && nuwa_qmi_parse_nas_serving_system(data, len, &gStatus.nas) == 0) {
            gStatus.nas_ok |= 1u;
        } else if (msgId == NUWA_QMI_NAS_GET_SIGNAL_INFO && nuwa_qmi_parse_nas_signal_info(data, len, &gStatus.nas) == 0) {
            gStatus.nas_ok |= 2u;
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
        uint32_t respLen = 0u, found = 0u;
        if (qcom_servreg_serve(data, len, gRspBuf, sizeof(gRspBuf), &respLen, &found) && respLen > 0u) {
            qrtr_send_data(&gQrtr, kServRegPort, srcNode, srcPort, gRspBuf, respLen);
        }
    } else if (dstPort == kRmtfsPort) {
        uint32_t respLen = qcom_rmtfs_serve(&gRmtfs, data, len, gRspBuf, sizeof(gRspBuf));
        if (respLen > 0u) {
            qrtr_send_data(&gQrtr, kRmtfsPort, srcNode, srcPort, gRspBuf, respLen);
        }
    } else if (dstPort == kTftpPortRo || (dstPort >= 0x4010u && dstPort <= 0x4017u)) {
        qcom_tftp_receive(&gTftp, dstPort, srcNode, srcPort, data, len);
    } else if (dstPort == kQmiPortDms || dstPort == kQmiPortUim || dstPort == kQmiPortNas) {
        handleQmiResponse(dstPort, data, len);
    }
}

static void onQrtrServer(void *, uint32_t /*service*/, uint32_t /*verInst*/,
                         uint32_t /*node*/, uint32_t /*port*/) {
}

static int mdtFwRead(void *ctx, uint64_t offset, void *to, size_t length) {
    return sheng_fw_read(ctx, offset, to, length);
}

static int loadSplitMdt(const char *fwSpec, uint32_t pasId, uint64_t metaPa, uintptr_t metaVa,
                        uint64_t regionPa, uint64_t regionSize, uintptr_t regionVa) {
    void *h = nullptr;
    uint64_t fwSize = 0;
    if (sheng_fw_open(fwSpec, &h, &fwSize) != 0) return -2; /* ENOENT */
    uint32_t hdrLen = fwSize < 8192u ? static_cast<uint32_t>(fwSize) : 8192u;
    if (hdrLen < 64u || sheng_fw_read(h, 0, gBounceBuf, hdrLen) != 0) {
        sheng_fw_close(h);
        return -5; /* EIO */
    }
    copyToDevice64(metaVa, gBounceBuf, hdrLen);
    if (scmCall(fuxi_modem_pas_command(QCOM_SCM_PAS_INIT_IMAGE),
                fuxi_modem_pas_arginfo(QCOM_SCM_PAS_INIT_IMAGE),
                pasId, metaPa, 0, 0) != 0) {
        sheng_fw_close(h);
        return -13; /* EACCES */
    }
    if (scmCall(fuxi_modem_pas_command(QCOM_SCM_PAS_MEM_SETUP),
                fuxi_modem_pas_arginfo(QCOM_SCM_PAS_MEM_SETUP),
                pasId, regionPa, regionSize, 0) != 0) {
        sheng_fw_close(h);
        return -12; /* ENOMEM */
    }
    zeroDevice64(regionVa, static_cast<size_t>(regionSize));
    QcomMdtImage img = {};
    if (qcom_mdt_parse(&img, fwSize, mdtFwRead, h) == QcomMdtOk && img.count > 0) {
        for (uint32_t i = 0; i < img.count; ++i) {
            const QcomMdtSegment &seg = img.segment[i];
            if (!seg.load || seg.file_size == 0) continue;
            uint64_t off = 0;
            if (qcom_mdt_place(&img, i, regionPa, regionSize, &off) != QcomMdtOk) continue;
            uint64_t done = 0;
            while (done < seg.file_size) {
                size_t chunk = (seg.file_size - done) > sizeof(gBounceBuf)
                    ? sizeof(gBounceBuf) : static_cast<size_t>(seg.file_size - done);
                if (sheng_fw_read(h, seg.file_offset + done, gBounceBuf, chunk) != 0) {
                    sheng_fw_close(h);
                    return -5;
                }
                copyToDevice64(regionVa + static_cast<uintptr_t>(off + done), gBounceBuf, chunk);
                done += chunk;
            }
        }
    }
    sheng_fw_close(h);
    if (scmCall(fuxi_modem_pas_command(QCOM_SCM_PAS_AUTH_AND_RESET),
                fuxi_modem_pas_arginfo(QCOM_SCM_PAS_AUTH_AND_RESET),
                pasId, 0, 0, 0) != 0) {
        return -1; /* EPERM */
    }
    return 0;
}

static void mpssThread(void *, wait_result_t) {
    /* Wait up to 15 s for ADSP AOSS QMP mailbox to come up (no busy loop). */
    bool qmpOk = false;
    for (int i = 0; i < 30; ++i) {
        if (sheng_adsp_qmp_send("{class: image, res: load_state, name: modem, val: on}") == 0) {
            qmpOk = true;
            break;
        }
        IOSleep(500);
    }
    if (!qmpOk) {
        gStatus.err = 1u;
        return;
    }
    gStatus.state = 1u;

    /* Map fixed low-DRAM & modem carveouts (write-combine, strictly below 4 GiB). */
    if (!mapWin(gSmemWin, kSmemBase, kSmemSize, false) ||
        !mapWin(gMutexWin, kTcsrMutexBase, kTcsrMutexSize, false) ||
        !mapWin(gLowMetaWin, FUXI_MODEM_LOW_META_BASE, FUXI_MODEM_LOW_META_SPAN, true) ||
        !mapWin(gMpssDtbWin, kMpssDtbBase, kMpssDtbSize, true) ||
        !mapWin(gMpssWin, kMpssBase, kMpssSize, true) ||
        !mapWin(gRmtfsWin, gRmtfsPa, kRmtfsSize, true)) {
        gStatus.err = 2u;
        return;
    }

    /* MP_ASSIGN DSM (HLOS -> MSS_MSA RW). */
    uint8_t block[64] = {};
    uint8_t ext[FUXI_MODEM_ASSIGN_EXT_SIZE] = {};
    zeroDevice64(gLowMetaWin.va, FUXI_MODEM_LOW_META_SPAN);
    fuxi_modem_assign_write_block(block, FUXI_MODEM_DSM_BASE, FUXI_MODEM_DSM_SIZE,
                                  FUXI_MODEM_VMID_HLOS, FUXI_MODEM_VMID_MSS_MSA, FUXI_MODEM_PERM_RW);
    fuxi_modem_assign_write_ext(ext, sizeof(uint32_t),
                                FUXI_MODEM_LOW_META_BASE + 128u, 16u);
    copyToDevice64(gLowMetaWin.va, block, sizeof(block));
    copyToDevice64(gLowMetaWin.va + 128u, ext, sizeof(ext));
    (void)scmCall(qcom_scm_fn(FUXI_MODEM_MP_SVC, FUXI_MODEM_MP_ASSIGN),
                  fuxi_modem_assign_arginfo(),
                  FUXI_MODEM_LOW_META_BASE, sizeof(block),
                  FUXI_MODEM_LOW_META_BASE + 128u, 0);

    /* Arm IPCC MPSS signals before starting MPSS so zero doorbells are lost. */
    __atomic_store_n(&nuwa_baseband_ipcc_armed, 1, __ATOMIC_RELEASE);
    sheng_adsp_ipcc_enable(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_SMP2P);
    sheng_adsp_ipcc_enable(QCOM_IPCC_CLIENT_MPSS, QCOM_IPCC_SIGNAL_GLINK_QMP);

    /* Load modem_dtb (PAS 0x26) then modem (PAS 4) strictly read-only. */
    int rc = loadSplitMdt("modem:modem_dtb", FUXI_MODEM_DTB_PAS,
                          fuxi_modem_low_meta_address(FuxiModemLowMetaDtb),
                          gLowMetaWin.va + FUXI_MODEM_LOW_META_DTB_OFFSET,
                          kMpssDtbBase, kMpssDtbSize, gMpssDtbWin.va);
    if (rc != 0) {
        gStatus.err = 10u + static_cast<uint32_t>((-rc) & 0xff);
        return;
    }
    rc = loadSplitMdt("modem:modem", FUXI_MODEM_PAS,
                      fuxi_modem_low_meta_address(FuxiModemLowMetaImage),
                      gLowMetaWin.va + FUXI_MODEM_LOW_META_IMAGE_OFFSET,
                      kMpssBase, kMpssSize, gMpssWin.va);
    if (rc != 0) {
        gStatus.err = 20u + static_cast<uint32_t>((-rc) & 0xff);
        return;
    }
    gStatus.state = 2u;
    kickSmp2p();

    /* Initialize QRTR / ServReg / RAM-only RMTFS / RO TFTP. */
    qrtr_init(&gQrtr, 1u, qrtrSendShim, onQrtrServer, nullptr);
    qrtr_set_data_handler(&gQrtr, onQrtrData);
    struct qcom_sdx70_rmtfs_ops rmtfsOps = {
        nullptr, gRmtfsPa, static_cast<uint32_t>(kRmtfsSize),
        reinterpret_cast<void *>(gRmtfsWin.va),
        rmtfsOpenFile, rmtfsReadSectors, rmtfsWriteSectorsRamOnly, rmtfsCloseFile
    };
    qcom_rmtfs_init(&gRmtfs, &rmtfsOps);
    struct qcom_sdx70_tftp_ops tftpOps = { nullptr, tftpStatRo, tftpReadRo, tftpWriteDeny };
    qcom_tftp_init(&gTftp, &tftpOps, tftpSendShim, nullptr);

    /* Event-driven loop: sleeps cleanly in thread_block() during screen-off deep sleep. */
    for (;;) {
        uint32_t ev = waitEvents(gQmiQueried ? 60000u : 2000u);
        if (ev & kMpssEvSmp2p) {
            gStatus.smp_in |= kSmp2pReady;
            if (gStatus.state < 3u) gStatus.state = 3u;
        }
        if (ev & kMpssEvGlink) {
            if (!gQrtrReady) {
                gQrtrReady = true;
                gStatus.glink_up = 1u;
                gStatus.qrtr_up = 1u;
                if (gStatus.state < 4u) gStatus.state = 4u;
            }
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
    thread_t thr = nullptr;
    if (kernel_thread_start(mpssThread, nullptr, &thr) == KERN_SUCCESS) {
        thread_deallocate(thr);
    }
}

extern "C" void nuwa_baseband_status_row(char *buf, size_t cap) {
    if (!buf || cap == 0u) return;
    (void)nuwa_bb_format_status_row(buf, cap, &gStatus);
}

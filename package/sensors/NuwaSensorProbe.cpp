// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 ADSP Sensors driver for Xiaomi 13 Pro (nuwa):
//   1. Strictly read-only physical UFS `persist` ext4 mount (NuwaExt4Ro) via native_ufs_part_find/read
//      + pure-RAM write/rename/tombstone overlay (NuwaPersistOverlay) -- ZERO writes to physical UFS persist.
//   2. Discovers nuwa's real sensor registry / chip hints dynamically (never hardcodes fuxi device parameters).
//   3. Attaches FastRPC INIT_ATTACH_SNS (sc=0x08010000) to ADSP sensor_pd and serves apps_std reverse RPC
//      backed by NuwaPersistOverlay (+ optional read-only /private/var/ngpu/sensors/ fallback).
//   4. Once QRTR 0x190 (sns_client) comes UP, discovers accel / gyro / ambient_light via SUID lookup,
//      streams accel+gyro (25 Hz) and als (on-change), feeds accel into SensorsOrient (SnoState), and
//      exports real-time telemetry to COM3 (`SENS`).
//
// Gated by boot-arg `sensors=0` to disable (default 1 when absent; no board.toml kernel_args added).
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "AppsSmmuLock.h"

extern "C" {
#include "ShengAdsp.h"
#include "QcomQrtr.h"
#include "QcomRpmh.h"
#include "SmmuBypass.h"
#include "NuwaExt4Ro.h"
#include "NuwaPersistOverlay.h"
#include "SensorsPb.h"
#include "SensorsSsc.h"
#include "SensorsFixed.h"
#include "SensorsFastrpc.h"
#include "SensorsOrient.h"

extern volatile int32_t native_adsp_stats[16];
extern volatile int32_t native_audio_pd[16] __attribute__((weak_import));
extern int native_ufs_part_find(const char *name, uint32_t *lun, uint64_t *first, uint64_t *blocks) __attribute__((weak_import));
extern int native_ufs_part_read(uint32_t lun, uint64_t lba, uint32_t blocks, void *dst) __attribute__((weak_import));

QcomQrtr *sheng_qrtr_get(void);
int sheng_qrtr_add_client(uint32_t port, QcomQrtrReceive receive, void *context);
int sheng_qrtr_send_data(uint32_t from_port, uint32_t node, uint32_t port, const uint8_t *data, uint32_t length);
int sheng_qrtr_find_service(uint32_t service, uint32_t *out_node, uint32_t *out_port);
ShengAdspChannel *nuwa_fastrpc_channel(void);
void nuwa_fastrpc_set_rx(void (*fn)(void *, const uint8_t *, uint32_t));

// Telemetry read by NuwaUsbDebug (`SENS` row):
// [0] stage (0 off, 1 persist_ro, 2 fastrpc_attach, 3 rev_loop, 4 q190_up, 5 streaming, negative=err)
// [1] err, [2] persist_ok, [3] persist_files, [4] fastrpc_rx, [5] apps_std_reqs,
// [6] q190_up, [7] found_mask (b0=accel,b1=gyro,b2=als), [8] stream_mask,
// [9] ev_accel, [10] ev_gyro, [11] ev_als, [12] orient_state, [13] orient_changes,
// [14] ov_entries, [15] persist_writes (ALWAYS 0)
volatile int32_t nuwa_sensor_stats[16];
volatile int32_t nuwa_sensor_accel[3];   // milli-m/s^2 (or 16.16 g once streaming)
volatile int32_t nuwa_sensor_gyro[3];    // 16.16 rad/s
volatile uint32_t nuwa_sensor_als;       // lux
char nuwa_sensor_chip[64];
char nuwa_sensor_frpc_trace[2048];

void nuwa_sensor_probe(void);
}

namespace {

constexpr uint32_t kSnsClientSvc = 0x190u;
constexpr uint32_t kFastrpcHandleInit = 1u;
constexpr uint32_t kFastrpcScInitAttachSns = (0u << 24) | (1u << 16); // FASTRPC_RMID_INIT_ATTACH = 0
constexpr uint64_t kSmmuPhys = 0x15000000ULL;
constexpr uint64_t kSmmuSize = 0x00100000ULL;
constexpr uint64_t kSensorLowPa = 0xd0800000ULL;
constexpr uint32_t kSensorBank = 4u;
constexpr uint16_t kSnsStreams[] = {0x1004u, 0x1084u, 0x1064u}; // sensors_pd compute-cb11 (NOT audio_pd 0x1005/0x1085/0x1065)
constexpr uint32_t kQrtrPortBase = 0x4100u;

enum Kind { kAccel = 0, kGyro = 1, kAls = 2, kKindCount = 3 };
const char *const kKindType[kKindCount] = {"accel", "gyro", "ambient_light"};

struct __attribute__((packed)) FastrpcMsg64 {
    uint32_t pid;
    uint32_t tid;
    uint64_t ctx;
    uint32_t handle;
    uint32_t sc;
    uint64_t addr;
    uint64_t size;
};

struct __attribute__((packed)) FastrpcRspV2 {
    uint64_t ctx;
    int32_t retval;
    uint32_t flags;
    uint32_t version;
};

struct __attribute__((packed)) FastrpcRemoteBuf { uint64_t pv; uint64_t len; };
struct __attribute__((packed)) FastrpcPhyPage { uint64_t addr; uint64_t size; };

struct PersistCtx { uint32_t lun; };

PersistCtx gPersistCtx;
NuwaExt4Vol *gExt4;
NuwaPersistOverlay *gOv;
ShengAdspChannel *gFastrpcCh;
volatile int32_t gFastrpcUp;
volatile uint32_t gFastrpcRxCount;
volatile uint32_t gNext2RxCount;
volatile uint32_t gNext2ErrStreak;

SscSuid gSuid[kKindCount];
volatile uint32_t gFoundMask;
volatile uint32_t gStreamMask;
uint32_t gSnsNode, gSnsPort;
volatile uint32_t gSnsUp;
SnoState gOrient;
SfxAxes gAxes[3];
uint16_t gTxn = 1u;

static uint64_t nowMs() {
    uint64_t ns = 0u;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

static void *ovAlloc(void *, size_t n) { return IOMallocData(n); }
static void  ovFree(void *, void *p, size_t n) { IOFreeData(p, n); }

static int persistReadBlocks(void *ctx, uint64_t lba4k, uint32_t count4k, uint8_t *dst) {
    // STRICTLY READ-ONLY: only calls native_ufs_part_read; zero write paths exist here.
    auto *p = static_cast<const PersistCtx *>(ctx);
    if (!native_ufs_part_read || !dst || count4k == 0u) return -5;
    return native_ufs_part_read(p->lun, lba4k, count4k, dst) ? 0 : -5;
}

static bool hasChipHint(const char *name) {
    static const char *const kHints[] = {
        "lsm6", "icm4", "bmi2", "bmi3", "ak09", "mmc5", "qmc", "tcs3", "stk3", "sx93", "bmp", "lps"
    };
    for (const char *h : kHints) {
        size_t hl = strlen(h);
        for (const char *p = name; *p; ++p) {
            bool match = true;
            for (size_t k = 0; k < hl; ++k) {
                char c = p[k];
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
                if (c != h[k]) { match = false; break; }
            }
            if (match) return true;
        }
    }
    return false;
}

static void appendChipHint(const char *name) {
    if (!name || !name[0]) return;
    char shortName[24];
    size_t n = 0;
    while (name[n] && name[n] != '.' && n + 1u < sizeof(shortName)) {
        shortName[n] = name[n];
        ++n;
    }
    shortName[n] = '\0';
    if (!n) return;
    // Avoid duplicates.
    if (nuwa_sensor_chip[0]) {
        const char *p = nuwa_sensor_chip;
        while (*p) {
            if (strncmp(p, shortName, n) == 0 && (p[n] == '\0' || p[n] == ',')) return;
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
    }
    size_t cur = strlen(nuwa_sensor_chip);
    if (cur + (cur ? 1u : 0u) + n + 1u >= sizeof(nuwa_sensor_chip)) return;
    if (cur) nuwa_sensor_chip[cur++] = ',';
    memcpy(nuwa_sensor_chip + cur, shortName, n + 1u);
}

static uint32_t scanPersistDir(const char *dirPath, uint32_t depth) {
    if (!gExt4 || !gExt4->mounted || depth > 3u) return 0u;
    NuwaExt4Node dir;
    if (nuwa_ext4_lookup(gExt4, dirPath, &dir) != 0 || !dir.is_dir) return 0u;
    uint32_t count = 0u;
    uint64_t cur = 0u;
    NuwaExt4DirEnt de;
    while (nuwa_ext4_readdir(gExt4, &dir, &cur, &de) > 0 && count < 512u) {
        if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) continue;
        ++count;
        if (de.file_type == 1u && hasChipHint(de.name)) {
            appendChipHint(de.name);
        } else if (de.file_type == 2u && depth < 2u &&
                   (strcmp(de.name, "registry") == 0 || strcmp(de.name, "cal_data") == 0)) {
            char sub[128];
            snprintf(sub, sizeof(sub), "%s/%s", dirPath, de.name);
            count += scanPersistDir(sub, depth + 1u);
        }
    }
    return count;
}

static bool mountPersistReadOnly() {
    if (!native_ufs_part_find || !native_ufs_part_read) {
        nuwa_sensor_stats[1] = -19;
        return false;
    }
    uint32_t lun = 0u;
    uint64_t first = 0u, blocks = 0u;
    if (!native_ufs_part_find("persist", &lun, &first, &blocks) || blocks < 4u) {
        nuwa_sensor_stats[1] = -2;
        return false;
    }
    gExt4 = static_cast<NuwaExt4Vol *>(IOMallocData(sizeof(NuwaExt4Vol)));
    gOv = static_cast<NuwaPersistOverlay *>(IOMallocData(sizeof(NuwaPersistOverlay)));
    if (!gExt4 || !gOv) {
        nuwa_sensor_stats[1] = -12;
        return false;
    }
    gPersistCtx.lun = lun;
    int rc = nuwa_ext4_mount(gExt4, persistReadBlocks, &gPersistCtx, first, blocks);
    if (rc != 0) {
        nuwa_sensor_stats[1] = rc;
        nuwa_ov_init(gOv, nullptr, ovAlloc, ovFree, nullptr);
        return false;
    }
    nuwa_ov_init(gOv, gExt4, ovAlloc, ovFree, nullptr);
    const uint32_t files = scanPersistDir("/sensors", 0u);
    nuwa_sensor_stats[2] = 1;
    nuwa_sensor_stats[3] = static_cast<int32_t>(files);
    nuwa_sensor_stats[15] = 0; // ALWAYS zero writes to physical persist
    nuwa_sensor_stats[0] = 1;
    IOLog("nuwa-sensors: RO persist lun=%u lba=%llu blks=%llu files=%u chip=%s\n",
          lun, (unsigned long long)first, (unsigned long long)blocks, files,
          nuwa_sensor_chip[0] ? nuwa_sensor_chip : "-");
    return true;
}

static uint32_t smmuRd(void *ctx, unsigned o) {
    return *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + o);
}
static void smmuWr(void *ctx, unsigned o, uint32_t v) {
    *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + o) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static bool voteSensorRailLdob9() {
    constexpr uint64_t kCmdDbPhys = 0x81c60000ULL;
    constexpr size_t kCmdDbSize = 0x20000u;
    constexpr uint64_t kRscPhys = 0x17a20000ULL;
    uint8_t *db = static_cast<uint8_t *>(IOMallocData(kCmdDbSize));
    if (!db) return false;
    IOMemoryDescriptor *mdDb = IOMemoryDescriptor::withPhysicalAddress(kCmdDbPhys, kCmdDbSize, kIODirectionInOut);
    IOMemoryMap *mapDb = mdDb ? mdDb->map(kIOMapInhibitCache) : nullptr;
    if (mdDb) mdDb->release();
    if (!mapDb) { IOFreeData(db, kCmdDbSize); return false; }
    uintptr_t dbVa = mapDb->getVirtualAddress();
    for (size_t i = 0; i < kCmdDbSize; i += 4u) {
        uint32_t w = *reinterpret_cast<volatile uint32_t *>(dbVa + i);
        memcpy(db + i, &w, 4u);
    }
    mapDb->release();

    QcomRpmhResource res = {};
    int rc = qcom_cmd_db_find(db, kCmdDbSize, "ldob9", &res);
    IOFreeData(db, kCmdDbSize);
    if (rc != 0) return false;

    IOMemoryDescriptor *mdRsc = IOMemoryDescriptor::withPhysicalAddress(kRscPhys, 0x10000u, kIODirectionInOut);
    IOMemoryMap *mapRsc = mdRsc ? mdRsc->map(kIOMapInhibitCache) : nullptr;
    if (mdRsc) mdRsc->release();
    if (!mapRsc) return false;
    uintptr_t rscVa = mapRsc->getVirtualAddress();
    const QcomRscLayout layout = qcom_rsc_layout(*reinterpret_cast<volatile uint32_t *>(rscVa));
    {
        AppsSmmuLock tcsOwner;
        if (!tcsOwner.ready()) { mapRsc->release(); return false; }
        auto send = [&](uint32_t address, uint32_t value) {
            QcomRpmhWrite writes[16];
            const unsigned n = qcom_rpmh_active_request(&layout, 2, &address, &value, 1, writes, 16);
            for (unsigned i = 0; i < n; ++i) {
                *reinterpret_cast<volatile uint32_t *>(rscVa + 0xd00u + writes[i].offset) = writes[i].value;
            }
            IOSleep(2);
            const unsigned m = qcom_rpmh_finish(&layout, 2, writes, 16);
            for (unsigned i = 0; i < m; ++i) {
                *reinterpret_cast<volatile uint32_t *>(rscVa + 0xd00u + writes[i].offset) = writes[i].value;
            }
        };
        // nuwa.dts ldob9 (pm_humu_l9): qcom,init-voltage = 0x2de600 (3008 mV), HPM mode 7, enable 1
        send(res.address + 8u, 7u);
        send(res.address, 3008u);
        send(res.address + 4u, 1u);
    }
    mapRsc->release();
    return true;
}

static bool setupSensorSmmu() {
    IOMemoryDescriptor *md = IOMemoryDescriptor::withPhysicalAddress(kSmmuPhys, kSmmuSize, kIODirectionInOut);
    IOMemoryMap *map = md ? md->map(kIOMapInhibitCache) : nullptr;
    if (md) md->release();
    if (!map) return false;
    void *va = reinterpret_cast<void *>(map->getVirtualAddress());
    uint32_t mask = 0u;
    {
        AppsSmmuLock lock;
        if (!lock.ready()) { map->release(); return false; }
        struct smmu_io io = {va, smmuRd, smmuWr};
        for (unsigned i = 0; i < sizeof(kSnsStreams) / sizeof(kSnsStreams[0]); ++i) {
            struct smmu_plan plan = smmu_plan_bypass(&io, kSnsStreams[i], kSensorLowPa, SFRPC_TOTAL_WINDOW_SIZE);
            const char *e = plan.error ? plan.error : smmu_configure_bypass(&io, &plan, kSnsStreams[i]);
            if (!e) mask |= (1u << i);
        }
    }
    map->release();
    return (mask & 1u) != 0u;
}

static void zeroWc(uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) p[i] = 0u;
}
static void copyWc(void *dst, const void *src, uint32_t n) {
    auto *d = static_cast<uint8_t *>(dst);
    auto *s = static_cast<const uint8_t *>(src);
    for (uint32_t i = 0; i < n; ++i) d[i] = s[i];
}

static char gHdrTrace[256];
static uint32_t gHdrTraceLen = 0u;
static char gErrTrace[900];
static uint32_t gErrTraceLen = 0u;
static char gLastRing[10][96];
static uint32_t gLastRingIdx = 0u;

static void frpcTraceAppend(const char *s) {
    if (!s) return;
    while (*s && gHdrTraceLen + 1u < sizeof(gHdrTrace)) {
        gHdrTrace[gHdrTraceLen++] = *s++;
    }
    gHdrTrace[gHdrTraceLen] = '\0';
    if (gLastRingIdx == 0u) {
        strlcpy(nuwa_sensor_frpc_trace, gHdrTrace, sizeof(nuwa_sensor_frpc_trace));
    }
}

static void frpcErrAppend(const char *s) {
    if (!s) return;
    while (*s && gErrTraceLen + 1u < sizeof(gErrTrace)) {
        gErrTrace[gErrTraceLen++] = *s++;
    }
    gErrTrace[gErrTraceLen] = '\0';
}

static void frpcTracePublish() {
    char out[2048];
    size_t pos = 0u;
    int n = snprintf(out + pos, sizeof(out) - pos, "%s| ERR: %s| LAST: ",
                     gHdrTrace, gErrTrace[0] ? gErrTrace : "(none) ");
    if (n > 0) pos += static_cast<size_t>(n) < sizeof(out) - pos ? static_cast<size_t>(n) : sizeof(out) - pos - 1u;
    const uint32_t total = gLastRingIdx;
    const uint32_t count = total < 10u ? total : 10u;
    const uint32_t start = total - count;
    for (uint32_t i = 0u; i < count && pos + 1u < sizeof(out); ++i) {
        const char *entry = gLastRing[(start + i) % 10u];
        int m = snprintf(out + pos, sizeof(out) - pos, "%s", entry);
        if (m > 0) pos += static_cast<size_t>(m) < sizeof(out) - pos ? static_cast<size_t>(m) : sizeof(out) - pos - 1u;
    }
    out[sizeof(out) - 1u] = '\0';
    memcpy(nuwa_sensor_frpc_trace, out, sizeof(nuwa_sensor_frpc_trace));
}

static void fastrpcRx(void *, const uint8_t *data, uint32_t length) {
    if (length >= sizeof(FastrpcRspV2)) {
        FastrpcRspV2 r = {};
        memcpy(&r, data, sizeof(r));
        if (r.ctx == 0x3a3ULL) return; // AudioProbe's audiopd reply
        if ((r.ctx & 0xffULL) != 0x52ULL || r.retval != 0 || r.flags != 0u) {
            char tb[48];
            snprintf(tb, sizeof(tb), "rx(%llx:%d/%x) ", (unsigned long long)r.ctx, r.retval, r.flags);
            frpcTraceAppend(tb);
        }
        __atomic_add_fetch(&gFastrpcRxCount, 1u, __ATOMIC_RELAXED);
        nuwa_sensor_stats[4] = static_cast<int32_t>(gFastrpcRxCount);
        if ((r.ctx & 0xffULL) == 0x52ULL) {
            if (r.retval != 0) {
                __atomic_add_fetch(&gNext2ErrStreak, 1u, __ATOMIC_RELAXED);
            } else {
                __atomic_store_n(&gNext2ErrStreak, 0u, __ATOMIC_RELEASE);
            }
            __atomic_add_fetch(&gNext2RxCount, 1u, __ATOMIC_RELAXED);
        }
        return;
    }
    char tb[24];
    snprintf(tb, sizeof(tb), "raw(%u) ", length);
    frpcTraceAppend(tb);
    __atomic_add_fetch(&gFastrpcRxCount, 1u, __ATOMIC_RELAXED);
    nuwa_sensor_stats[4] = static_cast<int32_t>(gFastrpcRxCount);
}

constexpr uint32_t kMaxOpenFiles = 32u;
constexpr uint32_t kMaxOpenDirs = 16u;

static const char *lookupSoc0Virtual(const char *path) {
    if (!path) return nullptr;
    if (strcmp(path, "/sys/devices/soc0/soc_id") == 0) return "519\n";
    if (strcmp(path, "/sys/devices/soc0/revision") == 0) return "2.0\n";
    if (strcmp(path, "/sys/devices/soc0/family") == 0) return "Snapdragon\n";
    if (strcmp(path, "/sys/devices/soc0/machine") == 0) return "Kalama\n";
    if (strcmp(path, "/sys/devices/soc0/platform_subtype") == 0) return "0\n";
    if (strcmp(path, "/sys/devices/soc0/platform_subtype_id") == 0) return "0\n";
    if (strcmp(path, "/sys/devices/soc0/platform_version") == 0) return "65536\n";
    if (strcmp(path, "/sys/devices/soc0/hw_platform") == 0) return "MTP\n";
    if (strcmp(path, "/vendor/etc/sensors/sns_reg_config") == 0) {
        return "version=2\n"
               "file=output=/mnt/vendor/persist/sensors/registry/registry\n"
               "file=hw_platform=/sys/devices/soc0/hw_platform\n"
               "file=platform_subtype=/sys/devices/soc0/platform_subtype\n"
               "file=platform_subtype_id=/sys/devices/soc0/platform_subtype_id\n"
               "file=platform_version=/sys/devices/soc0/platform_version\n"
               "file=soc_id=/sys/devices/soc0/soc_id\n"
               "file=revision=/sys/devices/soc0/revision\n";
    }
    return nullptr;
}

static bool isVirtualDir(const char *path) {
    if (!path) return false;
    return strcmp(path, "/vendor/etc/sensors") == 0 ||
           strcmp(path, "/vendor/etc/sensors/config") == 0 ||
           strcmp(path, "/odm/etc/sensors") == 0 ||
           strcmp(path, "/odm/etc/sensors/config") == 0 ||
           strcmp(path, "/vendor/etc/sensors/registry") == 0;
}

// Map apps_std path -> overlay path relative to persist root.
static bool mapPersistPath(const char *in, char *out, size_t cap) {
    if (!in || !in[0]) return false;
    static const char *const kPrefixes[] = {"/mnt/vendor/persist", "/persist"};
    for (const char *pfx : kPrefixes) {
        size_t n = strlen(pfx);
        if (strncmp(in, pfx, n) == 0 && (in[n] == '\0' || in[n] == '/')) {
            const char *rest = in[n] ? in + n : "/";
            if (strlen(rest) + 1u > cap) return false;
            strlcpy(out, rest, cap);
            return true;
        }
    }
    return false;
}

static void sendSscReq(unsigned kind, const SscSuid *suid, uint32_t msgId, const uint8_t *pay, uint32_t payLen) {
    if (!__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE)) return;
    uint8_t reqPb[256];
    const uint32_t rn = ssc_build_request(reqPb, sizeof(reqPb), suid, msgId, 0u, pay, payLen, -1);
    if (!rn) return;
    uint8_t qmi[320];
    const uint32_t qn = ssc_build_qmi_request(qmi, sizeof(qmi), gTxn++, reqPb, rn, -1);
    if (!qn) return;
    (void)sheng_qrtr_send_data(kQrtrPortBase + kind, gSnsNode, gSnsPort, qmi, qn);
}

static void onSscPacket(void *ctx, QcomQrtr *, uint32_t, uint32_t, uint32_t, const uint8_t *data, uint32_t length) {
    const unsigned kind = static_cast<unsigned>(reinterpret_cast<uintptr_t>(ctx));
    if (kind >= kKindCount) return;
    SscQmi q;
    if (ssc_qmi_parse(data, length, &q) != 0) return;
    if (q.type != SSC_QMI_INDICATION || (q.message != SSC_QMI_REPORT && q.message != SSC_QMI_JUMBO_REPORT)) return;

    int hasClient = 0;
    uint64_t cid = 0u;
    const uint8_t *msg = nullptr;
    uint32_t msgLen = 0u;
    if (ssc_qmi_report(&q, &hasClient, &cid, &msg, &msgLen) != 0 || !msg) return;

    SscEvents evs;
    if (ssc_events_open(&evs, msg, msgLen) != 0) return;
    SscEvent ev;
    while (ssc_events_next(&evs, &ev) == 1) {
        if (ev.msg_id == SSC_MSG_SUID_EVENT) {
            SscSuidEvent se;
            if (ssc_parse_suid_event(ev.payload, ev.length, &se) == 0 && se.count > 0u) {
                gSuid[kind] = se.suid[0];
                const uint32_t bit = 1u << kind;
                if ((__atomic_fetch_or(&gFoundMask, bit, __ATOMIC_ACQ_REL) & bit) == 0u) {
                    nuwa_sensor_stats[7] = static_cast<int32_t>(gFoundMask);
                    if (kind == kAccel || kind == kGyro) {
                        uint8_t cfg[32];
                        const uint32_t cn = ssc_build_sensor_config(cfg, sizeof(cfg), sfx_float_from_ratio(25u, 1u));
                        sendSscReq(kind, &gSuid[kind], SSC_MSG_SENSOR_CONFIG, cfg, cn);
                    } else {
                        sendSscReq(kind, &gSuid[kind], SSC_MSG_ON_CHANGE_CONFIG, nullptr, 0u);
                    }
                    __atomic_fetch_or(&gStreamMask, bit, __ATOMIC_RELEASE);
                    nuwa_sensor_stats[8] = static_cast<int32_t>(gStreamMask);
                    nuwa_sensor_stats[0] = 5;
                }
            }
        } else if (ev.msg_id == SSC_MSG_SENSOR_EVENT) {
            SscSensorEvent se;
            if (ssc_parse_sensor_event(ev.payload, ev.length, &se) != 0 || se.count == 0u) continue;
            if (kind == kAccel && se.count >= 3u) {
                int32_t raw[3] = {sfx_accel_ios(se.data[0]), sfx_accel_ios(se.data[1]), sfx_accel_ios(se.data[2])};
                int32_t mapped[3] = {0, 0, 0};
                sfx_axes_apply(&gAxes[0], raw, mapped);
                nuwa_sensor_accel[0] = mapped[0];
                nuwa_sensor_accel[1] = mapped[1];
                nuwa_sensor_accel[2] = mapped[2];
                __atomic_add_fetch(&nuwa_sensor_stats[9], 1, __ATOMIC_RELAXED);
                const int next = sno_update(&gOrient, mapped[0], mapped[1], mapped[2], nowMs());
                if (next >= 0) {
                    nuwa_sensor_stats[12] = next;
                    __atomic_add_fetch(&nuwa_sensor_stats[13], 1, __ATOMIC_RELAXED);
                }
            } else if (kind == kGyro && se.count >= 3u) {
                int32_t raw[3] = {sfx_fixed(se.data[0]), sfx_fixed(se.data[1]), sfx_fixed(se.data[2])};
                int32_t mapped[3] = {0, 0, 0};
                sfx_axes_apply(&gAxes[1], raw, mapped);
                nuwa_sensor_gyro[0] = mapped[0];
                nuwa_sensor_gyro[1] = mapped[1];
                nuwa_sensor_gyro[2] = mapped[2];
                __atomic_add_fetch(&nuwa_sensor_stats[10], 1, __ATOMIC_RELAXED);
            } else if (kind == kAls && se.count >= 1u) {
                nuwa_sensor_als = sfx_lux(se.data[0], 1000u);
                __atomic_add_fetch(&nuwa_sensor_stats[11], 1, __ATOMIC_RELAXED);
            }
        }
    }
}

static void startSscDiscovery() {
    uint32_t node = 0u, port = 0u;
    if (sheng_qrtr_find_service(kSnsClientSvc, &node, &port) != 0) return;
    if (__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE)) return;
    gSnsNode = node;
    gSnsPort = port;
    __atomic_store_n(&gSnsUp, 1u, __ATOMIC_RELEASE);
    nuwa_sensor_stats[6] = 1;
    nuwa_sensor_stats[0] = 4;

    const SscSuid lookupSuid = {0xababababababababULL, 0xababababababababULL};
    for (unsigned k = 0; k < kKindCount; ++k) {
        (void)sheng_qrtr_add_client(kQrtrPortBase + k, onSscPacket, reinterpret_cast<void *>(static_cast<uintptr_t>(k)));
        uint8_t pay[96];
        const uint32_t pn = ssc_build_suid_req(pay, sizeof(pay), kKindType[k], 1, 1);
        sendSscReq(k, &lookupSuid, SSC_MSG_SUID_REQ, pay, pn);
    }
}

struct OpenFile {
    bool used;
    bool write;
    bool append;
    bool eof;
    bool err;
    char path[NUWA_PERSIST_OV_MAX_PATH];
    uint32_t pos;
    uint32_t size;
};
struct OpenDir {
    bool used;
    char path[NUWA_PERSIST_OV_MAX_PATH];
    uint64_t cur;
};

static uint32_t gSensorMode = 1u;

static void sensorWorker(void *, wait_result_t) {
    sno_init(&gOrient);
    sfx_axes_identity(&gAxes[0]);
    sfx_axes_identity(&gAxes[1]);
    sfx_axes_identity(&gAxes[2]);
    char axesArg[48] = {};
    if (PE_parse_boot_arg_str("nuwa-sensors-axes", axesArg, sizeof(axesArg))) {
        (void)sfx_axes_parse(axesArg, &gAxes[0], &gAxes[1], &gAxes[2]);
    }

    // 1. Wait briefly for UFS and mount physical persist STRICTLY READ-ONLY.
    for (int i = 0; i < 40; ++i) {
        if (mountPersistReadOnly()) break;
        if (nuwa_sensor_stats[1] != -2 && nuwa_sensor_stats[1] != -19) break;
        IOSleep(250);
    }

    // 2. Always check whether QRTR 0x190 is already up; only attach FastRPC sensors_pd when sensors>=2.
    for (int i = 0; i < 80 && native_adsp_stats[0] < 12; ++i) IOSleep(250);
    if (native_adsp_stats[0] < 12) {
        nuwa_sensor_stats[1] = -19;
        return;
    }
    startSscDiscovery();
    if (gSensorMode < 2u) {
        nuwa_sensor_stats[1] = 0;
        return;
    }

    // Reuse AudioProbe's single fastrpcglink-apps-dsp channel (one channel per name on ADSP).
    for (int i = 0; i < 900 && !(gFastrpcCh = nuwa_fastrpc_channel()); ++i) IOSleep(100);
    if (!gFastrpcCh) {
        char tb[48];
        snprintf(tb, sizeof(tb), "no-ch(apd=%d/%d) ",
                 (&native_audio_pd[0] != nullptr) ? (int)native_audio_pd[0] : -99,
                 (&native_audio_pd[0] != nullptr) ? (int)native_audio_pd[1] : -99);
        frpcTraceAppend(tb);
        nuwa_sensor_stats[1] = -60;
        return;
    }
    nuwa_fastrpc_set_rx(fastrpcRx);
    __atomic_store_n(&gFastrpcUp, 1, __ATOMIC_RELEASE);

    (void)setupSensorSmmu();
    const bool ldob9Ok = voteSensorRailLdob9();
    frpcTraceAppend(ldob9Ok ? "l9=1 " : "l9=0 ");
    IOMemoryDescriptor *md = IOMemoryDescriptor::withPhysicalAddress(kSensorLowPa, SFRPC_TOTAL_WINDOW_SIZE, kIODirectionInOut);
    IOMemoryMap *map = md ? md->map(kIOMapWriteCombineCache) : nullptr;
    if (md) md->release();
    if (!map) {
        nuwa_sensor_stats[1] = -12;
        return;
    }
    uint8_t *va = reinterpret_cast<uint8_t *>(map->getVirtualAddress());
    const uint64_t dspBase = kSensorLowPa | (static_cast<uint64_t>(kSensorBank) << 32);
    const uint32_t clientId = 2001u; // avoid collision with audiopd (pid/tid 1002)
    nuwa_sensor_stats[0] = 2;

    // INIT_ATTACH_SNS (sc=0x00010000) in Region A (META@0x0, IN0@0x400)
    // Per Linux fastrpc.c:1357-1363,1951-1965: msg.pid=0 (kernel=true), args[0]=clientId
    {
        SfrpcBuf initBufs[1] = {
            {dspBase + SFRPC_A_IN0_OFF, 4ULL, dspBase, 4096ULL}
        };
        uint32_t attachPid = clientId;
        copyWc(va + SFRPC_A_IN0_OFF, &attachPid, 4u);
        (void)sfrpc_pack_meta(va + SFRPC_A_META_OFF, SFRPC_META_CAP, initBufs, 1u, nullptr);
    }
    __asm__ volatile("dsb sy" ::: "memory");

    FastrpcMsg64 msg = {};
    msg.pid = 0u; msg.tid = clientId; msg.ctx = 0x12ULL; // low 2 bits = SENSORS_PD (2)
    msg.handle = kFastrpcHandleInit; msg.sc = kFastrpcScInitAttachSns;
    msg.addr = dspBase; msg.size = 4096ULL;
    (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    IOSleep(300);

    // Check if sensor_pd already announced 0x190 without needing apps_std.
    startSscDiscovery();

    // Reverse RPC listener setup (LISTENER_INIT -> LISTENER_NEXT2 -> OPEN(adsp_default_listener))
    zeroWc(va + SFRPC_A_META_OFF, SFRPC_META_CAP);
    __asm__ volatile("dsb sy" ::: "memory");
    msg.pid = clientId; msg.tid = clientId;
    msg.ctx = 0x22ULL; msg.handle = 3u; msg.sc = 0x00000000u; msg.addr = 0u; msg.size = 0u;
    (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    IOSleep(150);

    // Prime LISTENER_NEXT2 in Region A (0x0000..0x7fff)
    {
        uint32_t initIn[4] = {0u, 0u, 0u, SFRPC_A_REQ_CAP};
        copyWc(va + SFRPC_A_IN0_OFF, initIn, sizeof(initIn));
        zeroWc(va + SFRPC_A_OUT0_OFF, 16u);
        SfrpcBuf nextInit[4] = {
            {dspBase + SFRPC_A_IN0_OFF, 16ULL, dspBase, SFRPC_A_WINDOW_SIZE},
            {0ULL, 0ULL, 0ULL, 0ULL},
            {dspBase + SFRPC_A_OUT0_OFF, 16ULL, dspBase, SFRPC_A_WINDOW_SIZE},
            {dspBase + SFRPC_A_REQ_OFF, SFRPC_A_REQ_CAP, dspBase, SFRPC_A_WINDOW_SIZE},
        };
        (void)sfrpc_pack_meta(va + SFRPC_A_META_OFF, SFRPC_META_CAP, nextInit, 4u, nullptr);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    msg.ctx = 0x52ULL; msg.handle = 3u; msg.sc = (4u << 24) | (2u << 16) | (2u << 8);
    msg.addr = dspBase; msg.size = SFRPC_A_WINDOW_SIZE;
    (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    IOSleep(100);

    // Open adsp_default_listener in disjoint Region B (0x8000..0x8fff)
    uint8_t *va2 = va + SFRPC_B_META_OFF;
    const uint64_t dspBase2 = dspBase + SFRPC_B_META_OFF;
    zeroWc(va2, SFRPC_B_WINDOW_SIZE);
    const char kDefUri[] = "adsp_default_listener";
    const uint32_t uriLen = sizeof(kDefUri);
    {
        uint32_t openIn0[2] = {uriLen, SFRPC_B_OUT1_CAP};
        copyWc(va + SFRPC_B_IN0_OFF, openIn0, sizeof(openIn0));
        copyWc(va + SFRPC_B_URI_OFF, kDefUri, uriLen);
        SfrpcBuf openBufs[4] = {
            {dspBase + SFRPC_B_IN0_OFF, 8ULL, dspBase2, SFRPC_B_WINDOW_SIZE},
            {dspBase + SFRPC_B_URI_OFF, uriLen, dspBase2, SFRPC_B_WINDOW_SIZE},
            {dspBase + SFRPC_B_OUT0_OFF, 8ULL, dspBase2, SFRPC_B_WINDOW_SIZE},
            {dspBase + SFRPC_B_OUT1_OFF, SFRPC_B_OUT1_CAP, dspBase2, SFRPC_B_WINDOW_SIZE},
        };
        (void)sfrpc_pack_meta(va2, SFRPC_META_CAP, openBufs, 4u, nullptr);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    msg.tid = clientId + 1u; msg.ctx = 0x72ULL; msg.handle = 0u;
    msg.sc = (0u << 24) | (2u << 16) | (2u << 8); msg.addr = dspBase2; msg.size = SFRPC_B_WINDOW_SIZE;
    (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    IOSleep(300);

    uint32_t openOut0[2] = {};
    copyWc(openOut0, va + SFRPC_B_OUT0_OFF, sizeof(openOut0));
    {
        char tb[36];
        snprintf(tb, sizeof(tb), "open=%x/%x ", openOut0[0], openOut0[1]);
        frpcTraceAppend(tb);
    }
    if (openOut0[0] != 0u) {
        msg.ctx = 0x92ULL; msg.handle = openOut0[0]; msg.sc = 0u; msg.addr = 0u; msg.size = 0u;
        (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));
    }

    auto *files = static_cast<OpenFile *>(IOMallocData(sizeof(OpenFile) * kMaxOpenFiles));
    auto *dirs = static_cast<OpenDir *>(IOMallocData(sizeof(OpenDir) * kMaxOpenDirs));
    auto *reqBuf = static_cast<uint8_t *>(IOMallocData(SFRPC_A_REQ_CAP));
    auto *ioBuf = static_cast<uint8_t *>(IOMallocData(SFRPC_A_PBUF_CAP));
    if (!files || !dirs || !reqBuf || !ioBuf) return;
    bzero(files, sizeof(OpenFile) * kMaxOpenFiles);
    bzero(dirs, sizeof(OpenDir) * kMaxOpenDirs);

    nuwa_sensor_stats[0] = 3;
    uint32_t lastNext2 = 0u;
    uint32_t nextHandle = 0x101u;
    uint8_t *req = va + SFRPC_A_REQ_OFF;
    uint8_t *pbuf = va + SFRPC_A_PBUF_OFF;

    for (uint32_t iter = 0; ; ++iter) {
        bool gotNext = false;
        for (int w = 0; w < 250; ++w) {
            if (__atomic_load_n(&gNext2RxCount, __ATOMIC_ACQUIRE) > lastNext2) {
                gotNext = true;
                lastNext2 = __atomic_load_n(&gNext2RxCount, __ATOMIC_ACQUIRE);
                break;
            }
            if (!__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE) && (w % 25) == 0) startSscDiscovery();
            IOSleep(20);
        }
        if (!gotNext) {
            frpcTracePublish();
            startSscDiscovery();
            continue;
        }
        if (__atomic_load_n(&gNext2ErrStreak, __ATOMIC_ACQUIRE) >= 3u) {
            frpcTraceAppend("spin-guard ");
            frpcTracePublish();
            break;
        }
        __atomic_add_fetch(&nuwa_sensor_stats[5], 1, __ATOMIC_RELAXED);
        __asm__ volatile("dsb sy" ::: "memory");
        uint32_t o0[4] = {};
        copyWc(o0, va + SFRPC_A_OUT0_OFF, sizeof(o0));
        const uint32_t rctx = o0[0], rh = o0[1], rsc = o0[2];
        const uint32_t rreq = o0[3] < SFRPC_A_REQ_CAP ? o0[3] : SFRPC_A_REQ_CAP;
        if (rreq) copyWc(reqBuf, req, rreq);

        const uint32_t nIn = (rsc >> 16) & 0xffu, nOut = (rsc >> 8) & 0xffu, method = (rsc >> 24) & 0x1fu;
        const uint8_t *inPtr[8] = {};
        uint32_t inLen[8] = {}, outLen[8] = {};
        uint32_t at = 0u;
        bool parsed = (nIn <= 8u && nOut <= 8u);
        for (uint32_t b = 0; parsed && b < nIn; ++b) {
            if (at + 4u > rreq) { parsed = false; break; }
            memcpy(&inLen[b], reqBuf + at, 4u); at += 4u;
            if (inLen[b]) { at = (at + 7u) & ~7u; if (at + inLen[b] > rreq) { parsed = false; break; } inPtr[b] = reqBuf + at; at += inLen[b]; }
        }
        for (uint32_t b = 0; parsed && b < nOut; ++b) {
            if (at + 4u > rreq) { parsed = false; break; }
            memcpy(&outLen[b], reqBuf + at, 4u); at += 4u;
        }
        uint32_t outOff[8] = {}, w0 = 0u;
        for (uint32_t b = 0; parsed && b < nOut; ++b) {
            w0 += 4u;
            if (outLen[b]) { w0 = (w0 + 7u) & ~7u; outOff[b] = w0; w0 += outLen[b]; }
        }
        if (w0 > SFRPC_A_PBUF_CAP) parsed = false;
        zeroWc(pbuf, w0 < SFRPC_A_PBUF_CAP ? (w0 + 8u <= SFRPC_A_PBUF_CAP ? w0 + 8u : SFRPC_A_PBUF_CAP) : SFRPC_A_PBUF_CAP);

        uint32_t prim[8] = {};
        if (parsed && nIn >= 1u && inPtr[0]) copyWc(prim, inPtr[0], inLen[0] < sizeof(prim) ? inLen[0] : sizeof(prim));
        auto str = [&](uint32_t b) -> const char * {
            return (b < nIn && inPtr[b] && inLen[b] && inPtr[b][inLen[b] - 1u] == 0)
                ? reinterpret_cast<const char *>(inPtr[b]) : "";
        };
        auto put = [&](uint32_t b, const void *src, uint32_t n) {
            if (b < nOut && n <= outLen[b]) copyWc(pbuf + outOff[b], src, n);
        };

        uint32_t prevRes = 2u; // ENOENT default
        uint32_t mid = (parsed && method == 31u) ? prim[0] : method;
        char mapped[NUWA_PERSIST_OV_MAX_PATH];

        if (parsed && rh == 0u && method == 0u) {
            if (strcmp(str(1), "apps_std") == 0) {
                uint32_t o[2] = {nextHandle++, 0u};
                put(0, o, 8u);
                prevRes = 0u;
            }
        } else if (parsed && rh == 0u && method == 1u) {
            prevRes = 0u;
        } else if (parsed && rh >= 0x101u && rh < nextHandle && gOv) {
            switch (mid) {
            case 0: case 19: { // fopen / fopen_with_env
                const char *name = (mid == 0u) ? str(1) : str(3);
                const char *mode = (mid == 0u) ? str(2) : str(4);
                bool write = (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'));
                bool append = (strchr(mode, 'a') != nullptr);
                const char *vSoc = (!write) ? lookupSoc0Virtual(name) : nullptr;
                if (vSoc) {
                    uint32_t slot = 0u;
                    while (slot < kMaxOpenFiles && files[slot].used) ++slot;
                    if (slot == kMaxOpenFiles) { prevRes = 24u; break; }
                    files[slot].used = true;
                    files[slot].write = false;
                    files[slot].append = false;
                    files[slot].pos = 0u;
                    files[slot].size = static_cast<uint32_t>(strlen(vSoc));
                    strlcpy(files[slot].path, name, sizeof(files[slot].path));
                    uint32_t h = 0x200u + slot;
                    put(0, &h, 4u);
                    prevRes = 0u;
                    break;
                }
                if (!mapPersistPath(name, mapped, sizeof(mapped))) { prevRes = 2u; break; }
                uint32_t slot = 0u;
                while (slot < kMaxOpenFiles && files[slot].used) ++slot;
                if (slot == kMaxOpenFiles) { prevRes = 24u; break; }
                uint64_t fsz = 0u;
                int kind = nuwa_ov_stat(gOv, mapped, &fsz);
                if (!write && kind != 1) { prevRes = 2u; break; }
                if (write) {
                    (void)nuwa_ov_write(gOv, mapped, "", 0u, append ? 1u : 0u, (strchr(mode, 'w') != nullptr) ? 1u : 0u);
                    (void)nuwa_ov_stat(gOv, mapped, &fsz);
                    nuwa_sensor_stats[14] = static_cast<int32_t>(gOv->used_count);
                }
                files[slot].used = true;
                files[slot].write = write;
                files[slot].append = append;
                files[slot].pos = append ? static_cast<uint32_t>(fsz) : 0u;
                files[slot].size = static_cast<uint32_t>(fsz);
                strlcpy(files[slot].path, mapped, sizeof(files[slot].path));
                uint32_t h = 0x200u + slot;
                put(0, &h, 4u);
                prevRes = 0u;
                break;
            }
            case 3: { // fclose
                uint32_t s = prim[0] - 0x200u;
                if (s < kMaxOpenFiles) files[s] = {};
                prevRes = 0u;
                break;
            }
            case 4: { // fread
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used || nOut < 2u) { prevRes = 9u; break; }
                uint32_t asked = (inLen[0] >= 8u) ? prim[1] : outLen[1];
                uint32_t want = outLen[1] < SFRPC_A_PBUF_CAP ? outLen[1] : SFRPC_A_PBUF_CAP;
                if (asked > 0u && asked < want) want = asked;
                const char *vSoc = lookupSoc0Virtual(files[s].path);
                if (vSoc) {
                    const uint32_t rem = (files[s].pos < files[s].size) ? (files[s].size - files[s].pos) : 0u;
                    const uint32_t rlen = (want < rem) ? want : rem;
                    uint32_t eof = (rlen < asked || (files[s].pos + rlen) >= files[s].size) ? 1u : 0u;
                    files[s].eof = (eof != 0u);
                    uint32_t res[2] = {rlen, eof};
                    put(0, res, 8u);
                    if (rlen) put(1, vSoc + files[s].pos, rlen);
                    files[s].pos += rlen;
                    prevRes = 0u;
                    break;
                }
                size_t got = 0u;
                if (nuwa_ov_read(gOv, files[s].path, files[s].pos, ioBuf, want, &got) == 0) {
                    files[s].pos += static_cast<uint32_t>(got);
                    uint32_t rlen = static_cast<uint32_t>(got);
                    uint32_t eof = (rlen < asked || files[s].pos >= files[s].size) ? 1u : 0u;
                    files[s].eof = (eof != 0u);
                    uint32_t res[2] = {rlen, eof};
                    put(0, res, 8u);
                    if (rlen) put(1, ioBuf, rlen);
                    prevRes = 0u;
                } else {
                    files[s].err = true;
                }
                break;
            }
            case 8: { // ftell
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                uint32_t pos = files[s].pos;
                put(0, &pos, 4u);
                prevRes = 0u;
                break;
            }
            case 9: { // fseek (fd, offset, whence)
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                int32_t off = static_cast<int32_t>(prim[1]);
                uint32_t whence = prim[2];
                int64_t np = 0;
                if (whence == 0u) np = off;
                else if (whence == 1u) np = static_cast<int64_t>(files[s].pos) + off;
                else if (whence == 2u) np = static_cast<int64_t>(files[s].size) + off;
                else { prevRes = 22u; break; }
                if (np < 0) np = 0;
                if (np > static_cast<int64_t>(files[s].size)) np = files[s].size;
                files[s].pos = static_cast<uint32_t>(np);
                files[s].eof = false;
                prevRes = 0u;
                break;
            }
            case 10: { // flen (fd, out u64 len)
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                uint64_t sz = files[s].size;
                put(0, &sz, 8u);
                prevRes = 0u;
                break;
            }
            case 11: { // rewind
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                files[s].pos = 0u; files[s].eof = false; files[s].err = false;
                prevRes = 0u;
                break;
            }
            case 12: { // feof
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                uint32_t v = files[s].eof ? 1u : 0u;
                if (nOut > 0u && outLen[0] == 1u) { uint8_t b = static_cast<uint8_t>(v); put(0, &b, 1u); }
                else put(0, &v, 4u);
                prevRes = 0u;
                break;
            }
            case 13: { // ferror
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                uint32_t v = files[s].err ? 1u : 0u;
                if (nOut > 0u && outLen[0] == 1u) { uint8_t b = static_cast<uint8_t>(v); put(0, &b, 1u); }
                else put(0, &v, 4u);
                prevRes = 0u;
                break;
            }
            case 14: { // clearerr
                uint32_t s = prim[0] - 0x200u;
                if (s < kMaxOpenFiles && files[s].used) { files[s].eof = false; files[s].err = false; }
                prevRes = 0u;
                break;
            }
            case 15: { // print_string
                prevRes = 0u;
                break;
            }
            case 16: { // getenv
                const char *k = str(1);
                const char *val = nullptr;
                if (strcmp(k, "ADSP_LIBRARY_PATH") == 0) val = "/vendor/lib/rfsa/adsp;/vendor/dsp/adsp";
                else if (strcmp(k, "DSP_LIBRARY_PATH") == 0) val = "/vendor/lib/rfsa/adsp";
                if (val && nOut > 0u) {
                    uint32_t vl = static_cast<uint32_t>(strlen(val) + 1u);
                    if (vl <= outLen[0]) { put(0, val, vl); prevRes = 0u; }
                    else prevRes = 2u;
                } else {
                    prevRes = 0xffffffffu; // -1 not found
                }
                break;
            }
            case 17: case 18: { // setenv / unsetenv
                prevRes = 0u;
                break;
            }
            case 20: { // fgets (fd, out buf, out bEOF)
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used || nOut < 1u) { prevRes = 9u; break; }
                uint32_t cap = (outLen[0] > 1u) ? (outLen[0] - 1u) : 0u;
                if (cap > SFRPC_A_PBUF_CAP - 1u) cap = SFRPC_A_PBUF_CAP - 1u;
                const char *vSoc = lookupSoc0Virtual(files[s].path);
                uint32_t rlen = 0u;
                bool eof = false;
                if (vSoc) {
                    while (rlen < cap && files[s].pos + rlen < files[s].size) {
                        char c = vSoc[files[s].pos + rlen];
                        ioBuf[rlen++] = static_cast<uint8_t>(c);
                        if (c == '\n') break;
                    }
                    files[s].pos += rlen;
                    eof = (files[s].pos >= files[s].size);
                } else {
                    size_t got = 0u;
                    if (nuwa_ov_read(gOv, files[s].path, files[s].pos, ioBuf, cap, &got) == 0) {
                        uint32_t n = static_cast<uint32_t>(got);
                        for (uint32_t i = 0u; i < n; ++i) {
                            ++rlen;
                            if (ioBuf[i] == '\n') break;
                        }
                        files[s].pos += rlen;
                        eof = (rlen == 0u || files[s].pos >= files[s].size);
                    } else {
                        files[s].err = true;
                        prevRes = 9u;
                        break;
                    }
                }
                ioBuf[rlen] = '\0';
                files[s].eof = eof;
                put(0, ioBuf, rlen + 1u);
                if (nOut >= 2u) {
                    uint8_t b = eof ? 1u : 0u;
                    if (outLen[1] == 1u) put(1, &b, 1u);
                    else { uint32_t be = eof ? 1u : 0u; put(1, &be, 4u); }
                }
                prevRes = 0u;
                break;
            }
            case 5: { // fwrite (pure-RAM overlay ONLY -- never writes physical UFS persist)
                uint32_t s = prim[0] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used || !files[s].write || nIn < 2u) { prevRes = 9u; break; }
                if (nuwa_ov_write(gOv, files[s].path, inPtr[1], inLen[1], 1u, 0u) == 0) {
                    files[s].pos += inLen[1];
                    if (files[s].pos > files[s].size) files[s].size = files[s].pos;
                    uint32_t wres[2] = {inLen[1], 0u};
                    put(0, wres, 8u);
                    nuwa_sensor_stats[14] = static_cast<int32_t>(gOv->used_count);
                    prevRes = 0u;
                } else {
                    prevRes = 28u;
                }
                break;
            }
            case 22: { // fileExists (out[0] is QAIC boolean: 1 byte!)
                uint32_t exists = 0u;
                const char *fn = str(1);
                if (lookupSoc0Virtual(fn) || isVirtualDir(fn)) {
                    exists = 1u;
                } else if (mapPersistPath(fn, mapped, sizeof(mapped))) {
                    exists = (nuwa_ov_stat(gOv, mapped, nullptr) != 0) ? 1u : 0u;
                }
                if (nOut > 0u && outLen[0] == 1u) {
                    uint8_t b = exists ? 1u : 0u;
                    put(0, &b, 1u);
                } else {
                    put(0, &exists, 4u);
                }
                prevRes = 0u;
                break;
            }
            case 24: { // fremove (tombstone in RAM)
                prevRes = (mapPersistPath(str(1), mapped, sizeof(mapped)) && nuwa_ov_remove(gOv, mapped) == 0) ? 0u : 2u;
                break;
            }
            case 26: { // opendir
                const char *dn = str(1);
                if (isVirtualDir(dn)) {
                    uint32_t d = 0u;
                    while (d < kMaxOpenDirs && dirs[d].used) ++d;
                    if (d == kMaxOpenDirs) { prevRes = 24u; break; }
                    dirs[d].used = true; dirs[d].cur = 0u;
                    strlcpy(dirs[d].path, dn, sizeof(dirs[d].path));
                    uint64_t h = 0x100u + d;
                    put(0, &h, 8u);
                    prevRes = 0u;
                    break;
                }
                if (!mapPersistPath(dn, mapped, sizeof(mapped)) || nuwa_ov_stat(gOv, mapped, nullptr) != 2) {
                    prevRes = 2u; break;
                }
                uint32_t d = 0u;
                while (d < kMaxOpenDirs && dirs[d].used) ++d;
                if (d == kMaxOpenDirs) { prevRes = 24u; break; }
                dirs[d].used = true; dirs[d].cur = 0u;
                strlcpy(dirs[d].path, mapped, sizeof(dirs[d].path));
                uint64_t h = 0x100u + d;
                put(0, &h, 8u);
                prevRes = 0u;
                break;
            }
            case 27: { // closedir
                uint32_t d = prim[0] - 0x100u;
                if (d < kMaxOpenDirs) dirs[d] = {};
                prevRes = 0u;
                break;
            }
            case 28: { // readdir
                uint32_t d = prim[0] - 0x100u;
                if (d >= kMaxOpenDirs || !dirs[d].used) { prevRes = 9u; break; }
                uint8_t ent[264] = {};
                int32_t ino = 1;
                memcpy(ent, &ino, 4u);
                char nm[96] = {};
                uint8_t isd = 0u;
                if (isVirtualDir(dirs[d].path)) {
                    uint32_t eof = 1u;
                    memcpy(ent + 260, &eof, 4u);
                } else if (nuwa_ov_readdir(gOv, dirs[d].path, &dirs[d].cur, nm, &isd) > 0) {
                    strlcpy(reinterpret_cast<char *>(ent + 4), nm, 255u);
                } else {
                    uint32_t eof = 1u;
                    memcpy(ent + 260, &eof, 4u);
                }
                put(0, ent, 264u);
                prevRes = 0u;
                break;
            }
            case 29: { // mkdir (RAM only)
                prevRes = (mapPersistPath(str(1), mapped, sizeof(mapped)) && nuwa_ov_mkdir(gOv, mapped) == 0) ? 0u : 22u;
                break;
            }
            case 30: { // rmdir (RAM only)
                prevRes = (mapPersistPath(str(1), mapped, sizeof(mapped)) && nuwa_ov_remove(gOv, mapped) == 0) ? 0u : 2u;
                break;
            }
            case 31: { // stat
                const char *sn = str(1);
                const char *vSoc = lookupSoc0Virtual(sn);
                uint64_t fsz = 0u;
                int kind = 0;
                if (isVirtualDir(sn)) {
                    kind = 2;
                    fsz = 0u;
                } else if (vSoc) {
                    kind = 1;
                    fsz = strlen(vSoc);
                } else if (mapPersistPath(sn, mapped, sizeof(mapped))) {
                    kind = nuwa_ov_stat(gOv, mapped, &fsz);
                }
                if (kind == 0) { prevRes = 2u; break; }
                uint8_t st[96] = {};
                uint64_t dev = 1ULL;
                uint64_t ino = 1ULL;
                for (const char *c = sn; *c; ++c) ino = ino * 131ULL + static_cast<uint8_t>(*c);
                if (ino == 0ULL) ino = 1ULL;
                uint32_t mode = (kind == 2) ? 040755u : 0100644u, nlink = 1u;
                int64_t ts = 1230768000LL;
                memcpy(st + 8, &dev, 8u);
                memcpy(st + 16, &ino, 8u);
                memcpy(st + 24, &mode, 4u);
                memcpy(st + 28, &nlink, 4u);
                memcpy(st + 40, &fsz, 8u);
                memcpy(st + 48, &ts, 8u);
                memcpy(st + 64, &ts, 8u);
                memcpy(st + 80, &ts, 8u);
                put(0, st, 96u);
                prevRes = 0u;
                break;
            }
            case 32: { // ftrunc (ext method: prim[0]=32, prim[1]=fd, prim[2]=new_len)
                uint32_t s = prim[1] - 0x200u;
                if (s >= kMaxOpenFiles || !files[s].used) { prevRes = 9u; break; }
                if (prim[2] == 0u && files[s].write) {
                    (void)nuwa_ov_write(gOv, files[s].path, "", 0u, 0u, 1u);
                    files[s].pos = 0u; files[s].size = 0u;
                }
                prevRes = 0u;
                break;
            }
            case 33: { // frename (RAM overlay only)
                char dstMapped[NUWA_PERSIST_OV_MAX_PATH];
                if (mapPersistPath(str(1), mapped, sizeof(mapped)) &&
                    mapPersistPath(str(2), dstMapped, sizeof(dstMapped)) &&
                    nuwa_ov_rename(gOv, mapped, dstMapped) == 0) {
                    prevRes = 0u;
                } else {
                    prevRes = 2u;
                }
                break;
            }
            case 2: case 23: // fflush / fsync (no-op in RAM overlay)
                prevRes = 0u;
                break;
            default:
                prevRes = 2u;
                break;
            }
        }

        if (parsed) {
            const char *pstr = "";
            if (rh == 0u && method == 0u) pstr = str(1);
            else if (rh >= 0x101u && mid == 19u) pstr = str(3);
            else if (rh >= 0x101u && (mid == 0u || mid == 22u || mid == 26u || mid == 29u || mid == 31u)) pstr = str(1);
            else if (rh >= 0x101u && mid == 33u) pstr = str(2);
            char tb[96];
            if (pstr && pstr[0]) {
                snprintf(tb, sizeof(tb), "r%u(%x:%x:%s)=%u ", iter, rh, mid, pstr, prevRes);
            } else if (prevRes != 0u) {
                char s2[32] = {};
                if (nIn > 1u && inPtr[1] && inLen[1]) {
                    uint32_t k = inLen[1] < 31u ? inLen[1] : 31u;
                    for (uint32_t j = 0; j < k; ++j) {
                        uint8_t c = inPtr[1][j];
                        s2[j] = (c >= 32 && c < 127) ? (char)c : '.';
                    }
                }
                snprintf(tb, sizeof(tb), "r%u(%x:%x:n=%u,l=%u/%u,'%s')=%u ",
                         iter, rh, mid, nIn, inLen[0], inLen[1], s2, prevRes);
            } else {
                snprintf(tb, sizeof(tb), "r%u(%x:%x)=%u ", iter, rh, mid, prevRes);
            }
            strlcpy(gLastRing[gLastRingIdx % 10u], tb, sizeof(gLastRing[0]));
            ++gLastRingIdx;
            if (iter < 4u) {
                frpcTraceAppend(tb);
            }
            if (prevRes != 0u && !(iter == 2u && strcmp(pstr, "oemconfig.so") == 0)) {
                frpcErrAppend(tb);
            }
            if (iter < 8u || prevRes != 0u || (iter & 31u) == 0u) {
                frpcTracePublish();
            }
        }

        uint32_t prevLen = 0u;
        if (parsed) {
            uint32_t w = 0u;
            for (uint32_t b = 0; b < nOut; ++b) {
                copyWc(pbuf + w, &outLen[b], 4u); w += 4u;
                if (outLen[b]) { w = (w + 7u) & ~7u; w += outLen[b]; }
            }
            prevLen = w;
        }
        {
            uint32_t nextIn0[4] = {rctx, prevRes, prevLen, SFRPC_A_REQ_CAP};
            copyWc(va + SFRPC_A_IN0_OFF, nextIn0, sizeof(nextIn0));
            zeroWc(va + SFRPC_A_OUT0_OFF, 16u);
            SfrpcBuf nextRep[4] = {
                {dspBase + SFRPC_A_IN0_OFF, 16ULL, dspBase, SFRPC_A_WINDOW_SIZE},
                {prevLen ? (dspBase + SFRPC_A_PBUF_OFF) : 0ULL, prevLen, dspBase, SFRPC_A_WINDOW_SIZE},
                {dspBase + SFRPC_A_OUT0_OFF, 16ULL, dspBase, SFRPC_A_WINDOW_SIZE},
                {dspBase + SFRPC_A_REQ_OFF, SFRPC_A_REQ_CAP, dspBase, SFRPC_A_WINDOW_SIZE},
            };
            (void)sfrpc_pack_meta(va + SFRPC_A_META_OFF, SFRPC_META_CAP, nextRep, 4u, nullptr);
        }
        __asm__ volatile("dsb sy" ::: "memory");
        msg.pid = clientId;
        msg.tid = clientId;
        msg.ctx = 0x52ULL + (static_cast<uint64_t>((iter + 1u) & 0xfffu) << 8);
        msg.handle = 3u;
        msg.sc = (4u << 24) | (2u << 16) | (2u << 8);
        msg.addr = dspBase; msg.size = SFRPC_A_WINDOW_SIZE;
        (void)sheng_adsp_send(gFastrpcCh, reinterpret_cast<const uint8_t *>(&msg), sizeof(msg));

        if (iter == 20u || iter == 60u) startSscDiscovery();
    }
}

} // namespace

extern "C" void nuwa_sensor_probe(void) {
    static int started = 0;
    if (started) return;
    unsigned enabled = 1u;
    if (PE_parse_boot_argn("sensors", &enabled, sizeof(enabled)) && enabled == 0u) return;
    gSensorMode = enabled;
    started = 1;
    thread_t th = nullptr;
    if (kernel_thread_start(sensorWorker, nullptr, &th) == KERN_SUCCESS) {
        thread_deallocate(th);
    }
}

// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 ADSP Sensors driver for Xiaomi 13 Pro (nuwa):
//   Uses UniXNU/QcomQshSensors (c6d6e7a) SensorsRpc.c + SensorsPack.c directly for the
//   ADSP sensor_pd FastRPC reverse file service (8 MiB arena at 0xd0800000, bank 4,
//   compute-cb11 streams {0x1004, 0x1084, 0x1064}, full apps_std + apps_mem support).
//   Reads nuwa's stock ODM/vendor configs from the in-memory SSCPACK1 image generated at
//   build time by scripts/prepare-nuwa-stock-sensors.py (zero vendor binaries in Git,
//   zero writes to physical UFS persist).
//
// Wave 1 (#11 + #30):
//   - Maps the 8 MiB FastRPC arena via IODeviceMemory::withRange(kIOMapAnywhere |
//     kIOMapWriteCombineCache) and zeroes it with 8-byte volatile writes + dsb sy
//     (never bzero/memset/DC ZVA on Device-GRE).
//   - Single-threaded QRTR TX ownership: onSscPacket() (ADSP thread) only records
//     discovered SUIDs/samples and wakes nuwa-sensors-rpc; all SSC enable/disable
//     requests are sent from sensorWorker().
//   - Clean screen-off stop / screen-on resume via NuwaSensorSleepPolicy.h so
//     non-wakeup sensors (accel/gyro/als) stop before PSCI mode=2 (1500 ms early).
//   - Adds TCS3720 proximity channel (SUID "proximity", SSC_MSG_PROXIMITY_EVENT 769 /
//     RECURRENT 1031) gated by NuwaProxHidPolicy.h DetectionMode (NEAR=0x0440, FAR=0x0).
//
// Gated by boot-arg `sensors=0` to disable (default 1 when absent).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "AppsSmmuLock.h"

extern "C" {
#include "ShengAdsp.h"
#include "QcomQrtr.h"
#include "SmmuBypass.h"
#include "SensorsRpc.h"
#include "SensorsPb.h"
#include "SensorsSsc.h"
#include "SensorsFixed.h"
#include "SensorsOrient.h"
#include "NuwaStockSensors.h"
#include "NuwaSensorSleepPolicy.h"
#include "NuwaProxHidPolicy.h"
#include "NuwaSensorHid.h"

extern volatile int32_t native_adsp_stats[16];
int sheng_qrtr_add_client(uint32_t port, QcomQrtrReceive receive, void *context);
int sheng_qrtr_send_data(uint32_t from_port, uint32_t node, uint32_t port, const uint8_t *data, uint32_t length);
int sheng_qrtr_find_service(uint32_t service, uint32_t *out_node, uint32_t *out_port);
ShengAdspChannel *nuwa_fastrpc_channel(void);
int nuwa_fastrpc_up(void);
void nuwa_fastrpc_set_rx(void (*fn)(void *, const uint8_t *, uint32_t));
void nuwa_fastrpc_set_state(void (*fn)(void *, int));

// Telemetry read by NuwaUsbDebug (`SENS` row):
// [0] stage (0 off, 1 rpc_ready, 2 fastrpc_attach, 3 rev_loop, 4 q190_up, 5 streaming, negative=err)
// [1] err, [2] pack_ok, [3] pack_bytes, [4] fastrpc_rx/opens, [5] apps_std_calls,
// [6] q190_up, [7] found_mask (b0=accel,b1=gyro,b2=als,b3=prox), [8] stream_mask,
// [9] ev_accel, [10] ev_gyro, [11] ev_als, [12] orient_state, [13] orient_changes,
// [14] rpc_missing, [15] persist_writes (ALWAYS 0)
volatile int32_t nuwa_sensor_stats[16];
volatile int32_t nuwa_sensor_accel[3];
volatile int32_t nuwa_sensor_gyro[3];
volatile uint32_t nuwa_sensor_als;
// [0] near (0/1), [1] raw_adc, [2] detection_mode (0/1/2), [3] slp_off_count
volatile int32_t nuwa_sensor_prox_state[4];
char nuwa_sensor_chip[64];
char nuwa_sensor_frpc_trace[2048];

void nuwa_sensor_probe(void);
void nuwa_sensors_display_power(int on);
void nuwa_sensors_set_prox_mode(uint64_t mode);
int nuwa_sensors_copy_prox_event(uint32_t type, uint16_t *mask_out, uint32_t *level_out);
int nuwa_sensors_is_busy(void);
}

namespace {

constexpr uint32_t kSnsClientSvc = 0x190u;
constexpr uint64_t kSmmuPhys = 0x15000000ULL;
constexpr uint64_t kSmmuSize = 0x000d0000ULL;
constexpr uint64_t kArenaPa = 0xd0800000ULL;
constexpr uint32_t kBank = 4u;
constexpr uint32_t kFastRpcPage = 0x1000u;
constexpr uint64_t kPageMask = static_cast<uint64_t>(kFastRpcPage) - 1ULL;
constexpr uint16_t kSnsStreams[] = {0x1004u, 0x1084u, 0x1064u};
constexpr uint32_t kQrtrPortBase = 0x4100u;

static_assert((kArenaPa & kPageMask) == 0, "FastRPC arena PA must be 4 KiB aligned");
static_assert((SSR_ARENA_BYTES & (kFastRpcPage - 1u)) == 0, "FastRPC arena size must be 4 KiB aligned");
static_assert((SSR_BOUNCE & (kFastRpcPage - 1u)) == 0, "FastRPC bounce size must be 4 KiB aligned");

enum Kind { kAccel = 0, kGyro = 1, kAls = 2, kProx = 3, kKindCount = 4 };
static_assert(static_cast<unsigned>(kKindCount) == static_cast<unsigned>(NUWA_SNS_COUNT), "Kind matches NuwaSnsChannel");
const char *const kKindType[kKindCount] = {"accel", "gyro", "ambient_light", "proximity"};

SsrCore *gCore = nullptr;
IOMemoryMap *gArenaMap = nullptr;
volatile uint32_t gPending = 0u;
volatile uint32_t gSnsUp = 0u;
volatile uint32_t gFoundMask = 0u;
volatile uint32_t gDisplayOn = 1u;
volatile uint32_t gProxModePending = 0u;
volatile uint64_t gProxModeValue = 0u;
volatile uint32_t gSnsCtrlDirty = 0u;
volatile uint32_t gSleepOffCount = 0u;

uint32_t gSnsNode = 0u, gSnsPort = 0u;
SscSuid gSuid[kKindCount];
SnoState gOrient;
SfxAxes gAxes[3];
uint16_t gTxn = 1u;
uint32_t gSensorMode = 1u;

NuwaSensorSleepState gSleep;
NuwaProxState gProx;
IOLock *gProxLock = nullptr;

char gTraceBuf[2048];
uint32_t gTraceLen = 0u;

static uint64_t nowMs(void *) {
    uint64_t ns = 0u;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns / 1000000ULL;
}

static void zeroDevice(volatile void *base, size_t bytes) {
    volatile uint64_t *p = reinterpret_cast<volatile uint64_t *>(base);
    const size_t words = bytes / sizeof(uint64_t);
    for (size_t i = 0; i < words; ++i) p[i] = 0ULL;
    volatile uint8_t *tail = reinterpret_cast<volatile uint8_t *>(p + words);
    for (size_t i = 0; i < (bytes & (sizeof(uint64_t) - 1u)); ++i) tail[i] = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
}

static void wakeRpc() {
    __atomic_store_n(&gPending, 1u, __ATOMIC_SEQ_CST);
    thread_wakeup((event_t)&gPending);
}

static void rpcReceive(void *, const uint8_t *data, uint32_t length) {
    SsrCore *core = gCore;
    if (!core || !data || length < 12u || data[0] != SSR_PD_SENSORS) return;
    ssr_core_receive(core, data, length);
    wakeRpc();
}

static void rpcState(void *, int up) {
    SsrCore *core = gCore;
    if (!core) return;
    ssr_core_channel(core, up);
    wakeRpc();
}

static int rpcSend(void *, const uint8_t *m, uint32_t n) {
    ShengAdspChannel *ch = nuwa_fastrpc_channel();
    return (ch && m && n) ? (sheng_adsp_send(ch, m, n) ? -1 : 0) : -1;
}

static void reconcileStreams();

static void rpcWait(void *, uint32_t ms) {
    /* Run pending SSC enable/disable/sleep transitions on this single RPC thread immediately,
     * even while ssr_core_step() stays blocked inside LISTENER_NEXT2. */
    if (__atomic_load_n(&gSnsCtrlDirty, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gProxModePending, __ATOMIC_ACQUIRE)) {
        reconcileStreams();
    }
    nuwa_sensor_hid_poll();
    if (__atomic_exchange_n(&gPending, 0u, __ATOMIC_SEQ_CST)) return;
    uint64_t deadline = 0u;
    clock_interval_to_deadline(ms ? ms : 1u, kMillisecondScale, &deadline);
    assert_wait_deadline((event_t)&gPending, THREAD_UNINT, deadline);
    if (__atomic_exchange_n(&gPending, 0u, __ATOMIC_SEQ_CST)) {
        clear_wait(current_thread(), THREAD_AWAKENED);
        return;
    }
    (void)thread_block(THREAD_CONTINUE_NULL);
    (void)__atomic_exchange_n(&gPending, 0u, __ATOMIC_ACQ_REL);
    if (__atomic_load_n(&gSnsCtrlDirty, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&gProxModePending, __ATOMIC_ACQUIRE)) {
        reconcileStreams();
    }
}

static void rpcTrace(void *, const char *line) {
    if (!line || !line[0]) return;
    IOLog("%s\n", line);
    const size_t n = strlen(line);
    if (gTraceLen + n + 3u >= sizeof(gTraceBuf)) {
        const size_t keep = sizeof(gTraceBuf) / 2u;
        if (gTraceLen > keep) {
            memmove(gTraceBuf, gTraceBuf + (gTraceLen - keep), keep);
            gTraceLen = static_cast<uint32_t>(keep);
        } else {
            gTraceLen = 0u;
        }
    }
    for (size_t i = 0; i < n && gTraceLen + 2u < sizeof(gTraceBuf); ++i) {
        gTraceBuf[gTraceLen++] = line[i];
    }
    gTraceBuf[gTraceLen++] = ' ';
    gTraceBuf[gTraceLen] = '\0';
    memcpy(nuwa_sensor_frpc_trace, gTraceBuf, sizeof(nuwa_sensor_frpc_trace));
}

static void rpcPublish(void *) {
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t smmuRd(void *ctx, unsigned o) {
    return *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + o);
}

static void smmuWr(void *ctx, unsigned o, uint32_t v) {
    *reinterpret_cast<volatile uint32_t *>(reinterpret_cast<uintptr_t>(ctx) + o) = v;
    __asm__ volatile("dsb sy" ::: "memory");
}

static int rpcPrepare(void *) {
    IODeviceMemory *dm = IODeviceMemory::withRange(kSmmuPhys, kSmmuSize);
    IOMemoryMap *map = dm ? dm->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (dm) dm->release();
    if (!map) return -12;
    uint32_t mask = 0u;
    const char *why = "";
    {
        AppsSmmuLock lock;
        if (!lock.ready()) {
            map->release();
            IOLog("[nuwa-sensors] rpc smmu lock busy\n");
            return -16;
        }
        struct smmu_io io = {reinterpret_cast<void *>(map->getVirtualAddress()), smmuRd, smmuWr};
        for (unsigned i = 0; i < sizeof(kSnsStreams) / sizeof(kSnsStreams[0]); ++i) {
            struct smmu_plan plan = smmu_plan_bypass(&io, kSnsStreams[i], kArenaPa, SSR_ARENA_BYTES);
            const char *e = plan.error ? plan.error : smmu_configure_bypass(&io, &plan, kSnsStreams[i]);
            if (!e) mask |= 1u << i;
            else why = e;
        }
    }
    map->release();
    char tb[64];
    snprintf(tb, sizeof(tb), "smmu=%#x %s", mask, why);
    rpcTrace(nullptr, tb);
    return (mask & 1u) ? 0 : -5;
}

static int rpcPackSize(void *, uint64_t *size) {
    if (!size) return SsrPackError;
    if (nuwa_stock_sensors_pack_size == 0u) return SsrPackAbsent;
    *size = nuwa_stock_sensors_pack_size;
    return SsrPackOk;
}

static int rpcPackRead(void *, uint64_t offset, void *to, uint32_t length) {
    if (!length) return 0;
    if (!to || offset > nuwa_stock_sensors_pack_size || length > nuwa_stock_sensors_pack_size - offset) {
        return -1;
    }
    memcpy(to, nuwa_stock_sensors_pack + offset, length);
    return 0;
}

static void *rpcAlloc(void *, uint32_t bytes) {
    return bytes ? IOMallocZero(bytes) : nullptr;
}

/* Called ONLY from sensorWorker() (single-threaded QRTR TX). */
static int sendSscReq(unsigned kind, const SscSuid *suid, uint32_t msgId, uint32_t delivery,
                      const uint8_t *pay, uint32_t payLen) {
    if (!__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE) || !suid) return -1;
    uint8_t reqPb[256];
    const uint32_t rn = ssc_build_request(reqPb, sizeof(reqPb), suid, msgId, delivery, pay, payLen, -1);
    if (!rn) return -1;
    uint8_t qmi[320];
    const uint32_t qn = ssc_build_qmi_request(qmi, sizeof(qmi), gTxn++, reqPb, rn, -1);
    if (!qn) return -1;
    return sheng_qrtr_send_data(kQrtrPortBase + kind, gSnsNode, gSnsPort, qmi, qn);
}

static void handleProxEvent(const uint8_t *payload, uint32_t length) {
    SscProximityEvent pe;
    if (ssc_parse_proximity_event(payload, length, &pe) != 0) return;
    NuwaProxAction act = {};
    if (gProxLock) IOLockLock(gProxLock);
    nuwa_prox_on_ssc_sample(&gProx, pe.type, pe.raw_adc, &act);
    nuwa_sensor_prox_state[0] = gProx.last_near;
    nuwa_sensor_prox_state[1] = static_cast<int32_t>(gProx.last_raw_adc);
    nuwa_sensor_prox_state[2] = static_cast<int32_t>(gProx.mode);
    if (gProxLock) IOLockUnlock(gProxLock);
    if (act.dispatch_now && &nuwa_sensor_hid_dispatch_proximity) {
        nuwa_sensor_hid_dispatch_proximity(pe.type == SSC_PROXIMITY_NEAR ? 1 : 0,
                                           static_cast<int32_t>(act.level));
    }
}

/* Runs in ADSP GLINK RX callback thread: NEVER calls sheng_qrtr_send_data()! */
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
                __asm__ volatile("dmb ishst" ::: "memory");
                const uint32_t bit = 1u << kind;
                if ((__atomic_fetch_or(&gFoundMask, bit, __ATOMIC_ACQ_REL) & bit) == 0u) {
                    nuwa_sensor_stats[7] = static_cast<int32_t>(__atomic_load_n(&gFoundMask, __ATOMIC_ACQUIRE));
                    __atomic_store_n(&gSnsCtrlDirty, 1u, __ATOMIC_RELEASE);
                    wakeRpc();
                }
            }
        } else if (kind == kProx &&
                   (ev.msg_id == SSC_MSG_PROXIMITY_EVENT || ev.msg_id == SSC_MSG_PROXIMITY_RECURRENT)) {
            if (nuwa_prox_should_route_769(1, evs.suid.low, evs.suid.high,
                                           gSuid[kProx].low, gSuid[kProx].high)) {
                handleProxEvent(ev.payload, ev.length);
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
                if (&nuwa_sensor_hid_dispatch_sample) {
                    nuwa_sensor_hid_dispatch_sample(0u, mapped[0], mapped[1], mapped[2]);
                }
                const int next = sno_update(&gOrient, mapped[0], mapped[1], mapped[2], nowMs(nullptr));
                if (next >= 0) {
                    nuwa_sensor_stats[12] = next;
                    __atomic_add_fetch(&nuwa_sensor_stats[13], 1, __ATOMIC_RELAXED);
                    if (&nuwa_sensor_hid_dispatch_orientation) {
                        nuwa_sensor_hid_dispatch_orientation(next);
                    }
                }
            } else if (kind == kGyro && se.count >= 3u) {
                int32_t raw[3] = {sfx_fixed(se.data[0]), sfx_fixed(se.data[1]), sfx_fixed(se.data[2])};
                int32_t mapped[3] = {0, 0, 0};
                sfx_axes_apply(&gAxes[1], raw, mapped);
                nuwa_sensor_gyro[0] = mapped[0];
                nuwa_sensor_gyro[1] = mapped[1];
                nuwa_sensor_gyro[2] = mapped[2];
                __atomic_add_fetch(&nuwa_sensor_stats[10], 1, __ATOMIC_RELAXED);
                if (&nuwa_sensor_hid_dispatch_sample) {
                    nuwa_sensor_hid_dispatch_sample(1u, mapped[0], mapped[1], mapped[2]);
                }
            } else if (kind == kAls && se.count >= 1u) {
                const uint32_t lux = sfx_lux(se.data[0], 1000u);
                nuwa_sensor_als = lux;
                __atomic_add_fetch(&nuwa_sensor_stats[11], 1, __ATOMIC_RELAXED);
                if (&nuwa_sensor_hid_dispatch_light) {
                    nuwa_sensor_hid_dispatch_light(static_cast<int32_t>(lux));
                }
            }
        }
    }
}

/* Single-threaded reconciliation of SSC subscriptions against sleep & prox policy. */
static void reconcileStreams() {
    if (!__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE)) return;

    if (__atomic_exchange_n(&gProxModePending, 0u, __ATOMIC_ACQ_REL)) {
        const uint64_t val = __atomic_load_n(&gProxModeValue, __ATOMIC_ACQUIRE);
        NuwaProxAction pact = {};
        if (gProxLock) IOLockLock(gProxLock);
        nuwa_prox_set_detection_mode(&gProx, val, &pact);
        nuwa_sensor_prox_state[2] = static_cast<int32_t>(gProx.mode);
        const int wanted = gProx.ssc_wanted;
        if (gProxLock) IOLockUnlock(gProxLock);
        gSleep.prox_wanted = wanted;
        if (pact.dispatch_now && &nuwa_sensor_hid_dispatch_proximity) {
            nuwa_sensor_hid_dispatch_proximity(pact.mask ? 1 : 0, static_cast<int32_t>(pact.level));
        }
    }

    (void)__atomic_exchange_n(&gSnsCtrlDirty, 0u, __ATOMIC_ACQ_REL);
    gSleep.q190_up = 1;
    gSleep.display_on = __atomic_load_n(&gDisplayOn, __ATOMIC_ACQUIRE) ? 1 : 0;
    gSleep.found_mask = __atomic_load_n(&gFoundMask, __ATOMIC_ACQUIRE);

    NuwaSensorSleepActions act;
    nuwa_sns_sleep_recompute(&gSleep, &act);

    for (unsigned k = 0; k < kKindCount; ++k) {
        const uint32_t bit = 1u << k;
        if (act.disable_mask & bit) {
            if (sendSscReq(k, &gSuid[k], SSC_MSG_DISABLE_REQ, act.delivery[k], nullptr, 0u) == 0) {
                gSleep.active_mask &= ~bit;
                if (k == kProx) {
                    if (gProxLock) IOLockLock(gProxLock);
                    gProx.ssc_active = 0;
                    if (gProxLock) IOLockUnlock(gProxLock);
                }
                if (!gSleep.display_on) {
                    nuwa_sensor_prox_state[3] = static_cast<int32_t>(__atomic_add_fetch(&gSleepOffCount, 1u, __ATOMIC_RELAXED));
                }
            } else {
                __atomic_store_n(&gSnsCtrlDirty, 1u, __ATOMIC_RELEASE);
            }
        }
        if (act.enable_mask & bit) {
            int rc = -1;
            if (k == kAccel || k == kGyro) {
                uint8_t cfg[32];
                const uint32_t cn = ssc_build_sensor_config(cfg, sizeof(cfg), sfx_float_from_ratio(25u, 1u));
                rc = sendSscReq(k, &gSuid[k], SSC_MSG_SENSOR_CONFIG, act.delivery[k], cfg, cn);
            } else {
                rc = sendSscReq(k, &gSuid[k], SSC_MSG_ON_CHANGE_CONFIG, act.delivery[k], nullptr, 0u);
            }
            if (rc == 0) {
                gSleep.active_mask |= bit;
                if (k == kProx) {
                    if (gProxLock) IOLockLock(gProxLock);
                    gProx.ssc_active = 1;
                    if (gProxLock) IOLockUnlock(gProxLock);
                }
                nuwa_sensor_stats[0] = 5;
            } else {
                __atomic_store_n(&gSnsCtrlDirty, 1u, __ATOMIC_RELEASE);
            }
        }
    }
    nuwa_sensor_stats[7] = static_cast<int32_t>(gSleep.found_mask);
    nuwa_sensor_stats[8] = static_cast<int32_t>(gSleep.active_mask);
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
        sendSscReq(k, &lookupSuid, SSC_MSG_SUID_REQ, SSC_DELIVERY_NO_WAKEUP, pay, pn);
    }
}

static void publishRpcStats() {
    const SsrCore *core = gCore;
    if (!core) return;
    const SsrStatus &s = core->status;
    if (!__atomic_load_n(&gSnsUp, __ATOMIC_ACQUIRE)) {
        nuwa_sensor_stats[0] = (s.stage < 0) ? s.stage : (s.stage >= SsrStListen ? 3 : 2);
    }
    nuwa_sensor_stats[1] = s.error;
    nuwa_sensor_stats[4] = static_cast<int32_t>(s.opens);
    nuwa_sensor_stats[5] = static_cast<int32_t>(s.calls);
    nuwa_sensor_stats[14] = static_cast<int32_t>(s.missing);
    nuwa_sensor_stats[15] = 0; // ALWAYS zero writes to physical UFS persist
}

static void sensorWorker(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "nuwa-sensors-rpc");
    sno_init(&gOrient);
    sfx_axes_identity(&gAxes[0]);
    sfx_axes_identity(&gAxes[1]);
    sfx_axes_identity(&gAxes[2]);
    nuwa_sns_sleep_init(&gSleep, __atomic_load_n(&gDisplayOn, __ATOMIC_ACQUIRE) ? 1 : 0);
    unsigned proxAlways = 0u;
    PE_parse_boot_argn("sensors-prox-always", &proxAlways, sizeof(proxAlways));
    nuwa_prox_init(&gProx, proxAlways ? 1 : 0);
    gSleep.prox_wanted = gProx.ssc_wanted;
    gProxLock = IOLockAlloc();

    char axesArg[48] = {};
    if (PE_parse_boot_arg_str("nuwa-sensors-axes", axesArg, sizeof(axesArg))) {
        (void)sfx_axes_parse(axesArg, &gAxes[0], &gAxes[1], &gAxes[2]);
    }

    strlcpy(nuwa_sensor_chip, "sscpack1", sizeof(nuwa_sensor_chip));
    nuwa_sensor_stats[2] = (nuwa_stock_sensors_pack_size > 0u) ? 1 : 0;
    nuwa_sensor_stats[3] = static_cast<int32_t>(nuwa_stock_sensors_pack_size);
    nuwa_sensor_stats[15] = 0;
    nuwa_sensor_stats[0] = 1;

    for (int i = 0; i < 80 && native_adsp_stats[0] < 12; ++i) IOSleep(250);
    if (native_adsp_stats[0] < 12) {
        nuwa_sensor_stats[1] = -19;
        thread_terminate(current_thread());
        return;
    }
    startSscDiscovery();
    reconcileStreams();
    if (gSensorMode < 2u) {
        thread_terminate(current_thread());
        return;
    }

    ShengAdspChannel *ch = nullptr;
    for (int i = 0; i < 900 && !(ch = nuwa_fastrpc_channel()); ++i) IOSleep(100);
    if (!ch) {
        rpcTrace(nullptr, "no-fastrpc-ch");
        nuwa_sensor_stats[1] = -60;
        thread_terminate(current_thread());
        return;
    }

    IODeviceMemory *arenaDm = IODeviceMemory::withRange(kArenaPa, SSR_ARENA_BYTES);
    gArenaMap = arenaDm ? arenaDm->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
    if (arenaDm) arenaDm->release();
    if (!gArenaMap) {
        nuwa_sensor_stats[1] = -12;
        thread_terminate(current_thread());
        return;
    }
    /* Zero the entire 8 MiB FastRPC arena with volatile 64-bit stores + dsb sy
     * (never bzero/memset/DC ZVA on Device-GRE memory). */
    zeroDevice(reinterpret_cast<volatile void *>(gArenaMap->getVirtualAddress()), SSR_ARENA_BYTES);

    uint8_t *bounce = static_cast<uint8_t *>(IOMallocZero(SSR_BOUNCE));
    gCore = static_cast<SsrCore *>(IOMallocZero(sizeof(SsrCore)));
    if (!gCore || !bounce) {
        if (bounce) IOFree(bounce, SSR_BOUNCE);
        if (gCore) { IOFree(gCore, sizeof(SsrCore)); gCore = nullptr; }
        gArenaMap->release();
        gArenaMap = nullptr;
        nuwa_sensor_stats[1] = -12;
        thread_terminate(current_thread());
        return;
    }

    static const SsrOps kOps = {
        nullptr, nowMs, rpcSend, rpcWait, rpcTrace, rpcPublish,
        rpcPrepare, rpcPackSize, rpcPackRead, rpcAlloc,
    };
    const SsrConfig cfg = {
        reinterpret_cast<uint8_t *>(gArenaMap->getVirtualAddress()),
        kArenaPa,
        SSR_ARENA_BYTES,
        bounce,
        4242u,
        kBank,
        1u,
    };
    ssr_core_init(gCore, &kOps, &cfg);
    nuwa_fastrpc_set_rx(rpcReceive);
    nuwa_fastrpc_set_state(rpcState);
    ssr_core_channel(gCore, nuwa_fastrpc_up() ? 1 : 0);
    wakeRpc();

    for (;;) {
        publishRpcStats();
        startSscDiscovery();
        reconcileStreams();
        if (&nuwa_sensor_hid_poll) nuwa_sensor_hid_poll();
        if (!ssr_core_step(gCore)) break;
        publishRpcStats();
        startSscDiscovery();
        reconcileStreams();
    }
    publishRpcStats();
    thread_terminate(current_thread());
}

} // namespace

extern "C" void nuwa_sensors_display_power(int on) {
    const uint32_t next = on ? 1u : 0u;
    if (__atomic_exchange_n(&gDisplayOn, next, __ATOMIC_ACQ_REL) != next) {
        __atomic_store_n(&gSnsCtrlDirty, 1u, __ATOMIC_RELEASE);
        wakeRpc();
    }
}

extern "C" void nuwa_sensors_set_prox_mode(uint64_t mode) {
    __atomic_store_n(&gProxModeValue, mode, __ATOMIC_RELEASE);
    __atomic_store_n(&gProxModePending, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&gSnsCtrlDirty, 1u, __ATOMIC_RELEASE);
    wakeRpc();
}

extern "C" int nuwa_sensors_copy_prox_event(uint32_t type, uint16_t *mask_out, uint32_t *level_out) {
    int ok = 0;
    if (gProxLock) IOLockLock(gProxLock);
    ok = nuwa_prox_copy_event(&gProx, type, mask_out, level_out);
    if (gProxLock) IOLockUnlock(gProxLock);
    return ok;
}

extern "C" int nuwa_sensors_is_busy(void) {
    return nuwa_sns_sleep_is_busy(&gSleep) || __atomic_load_n(&gSnsCtrlDirty, __ATOMIC_ACQUIRE) ? 1 : 0;
}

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

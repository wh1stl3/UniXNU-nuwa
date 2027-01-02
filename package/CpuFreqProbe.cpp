// SPDX-License-Identifier: BSD-2-Clause-Patent
// CPU frequency, L3, and LPDDR5X/ACV RPMh BCM governor for SM8550 (Xiaomi 13 Pro / nuwa):
//   cpufreq=1  read-only; 2  d0 max; 3  all domains + L3 max; 4  16 ms governor + thermal caps + L3/DDR BCM tiers.
// Adapted for nuwa 22G100: handheld thermal envelope (ThermalPolicy.h), 60 Hz idle relaxation (heavy_framing / mem_tier),
// Gold core-parking LMh protection (sched_perfcontrol_update_recommended_cores), nuwa_cpufreq_wake + nuwa_cpufreq_display_power.
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <kern/kern_types.h>
#include <mach/mach_time.h>
#include <machine/machine_routines.h>
#include <string.h>
#include "AppsSmmuLock.h"
#include "CpuFreqSnapshot.h"
#include "QcomRpmh.h"
#include "ThermalProbe.h"
#include "ThermalPolicy.h"
#include "NuwaCpuFreqPolicy.h"
#include "NuwaCpuGpuWaitPolicy.h"
#include "NuwaWave9Policy.h"
#include "NuwaCpussLlcc.h"
#include "common/NuwaRpmhTcsPolicy.h"
#include "power/NuwaSchedPolicy.h"
#include "power/NuwaPowerOptPolicy.h"
#include "power/NuwaPrimeParkPolicy.h"

extern volatile uint32_t vt_host_frames_out __attribute__((weak_import));
extern volatile uint32_t vt_host_sessions __attribute__((weak_import));

extern "C" {
volatile uint32_t nuwa_sched_panel_dark = 0u;
volatile uint64_t nuwa_sched_touch_boost_until_ns = 0ULL;
volatile uint64_t nuwa_sched_compute_burst_until_ns = 0ULL;
volatile uint64_t nuwa_wi_overrun_until_ns = 0ULL;
volatile uint32_t nuwa_wi_overruns = 0u;
extern void nuwa_gpu_dcvs_wake(void) __attribute__((weak_import));
extern void nuwa_cpufreq_wake(void);
char native_cpufreq_row[120];
volatile uint32_t native_cpufreq_stage;
volatile uint32_t native_cpuss_llcc[11];
// Mode 4, per domain over the last 10 s: level changes, mean MHz, mean busy % of the busiest CPU
volatile uint32_t native_cpufreq_gov[9];
// Mode 4: touch boosts started since boot
volatile uint32_t native_cpufreq_boosts;
// Mode 4: frame floors started, 16 ms windows spent in one
volatile uint32_t native_cpufreq_frame[2];
// Mode 4, per domain: busy windows (busiest CPU >= 50 %), throttled ones among them, lowest domain state (MHz) in a throttled one
volatile uint32_t native_cpufreq_throttle[9];
// Mode 4, per domain over the last 10 s: windows whose busiest CPU was at least 90 % busy, those of them voted below the highest level,
// the running frequency in them as a percentage of the vote
volatile uint32_t native_cpufreq_ramp[9];
struct native_cpufreq_rec {uint64_t abs; uint16_t vote_mhz[3], state_mhz[3], busy_pm[3]; uint16_t flags; uint32_t reserved;};
struct native_cpufreq_rec *native_cpufreq_ring;
volatile uint32_t native_cpufreq_count;
extern volatile uint32_t native_adreno_method_stats[22][4];
extern volatile uint32_t native_legacy_swapstat[16] __attribute__((weak_import));
extern volatile uint32_t native_hid_input_events[8];
extern volatile int32_t native_thermal_now[8];
volatile uint32_t nuwa_therm_cpu_cap_pct = 100u;
volatile uint32_t nuwa_therm_gpu_max_lvl = 8u;
volatile uint32_t nuwa_gpu_busy_pct = 0u;
bool sheng_thermal_boost_snapshot(ShengThermalBoostSnapshot *out);
extern volatile uint32_t armcpu_cpu_init_completed;
extern volatile uint64_t native_legacy_last_display_wait __attribute__((weak_import));
extern int armcpu_psci_idle_control(int set, int value) __attribute__((weak_import));
extern int armcpu_spi_park_to_boot(int park) __attribute__((weak_import));
extern volatile uint32_t sheng_sched_low_power __attribute__((weak_import));
extern volatile uint32_t nuwa_sched_diag[6] __attribute__((weak_import));
extern "C" uint32_t nuwa_sched_diag_sum(unsigned idx) __attribute__((weak_import));
extern volatile uint64_t native_data_io_reads __attribute__((weak_import));
extern volatile uint64_t native_data_io_read_bytes __attribute__((weak_import));

/* Monotonic cumulative power-profile counters (read-only telemetry for COM5 `pwr`). */
static uint64_t gPwrCpuTotalNs = 0ULL;
static uint64_t gPwrCpuBandNs[3][4] = {};
static uint64_t gPwrCpuBusyNs[3] = {};
static uint64_t gPwrMemTierNs[3] = {};
static uint64_t gPwrL3TierNs[3] = {};
static uint32_t gPwrCpuCurMhz[3] = {};
static uint32_t gPwrMemCurTier = 0u;
static uint32_t gPwrL3CurMhz = 0u;
extern void nuwa_panel_set_ar_div(uint32_t div) __attribute__((weak_import));
extern void nuwa_trace_event_export(uint16_t cat, uint16_t op, uint32_t arg0, uint64_t arg1) __attribute__((weak_import));
void sched_perfcontrol_update_recommended_cores(uint32_t recommended_cores);
uint64_t sheng_cpu_idle_mach(int cpu);
}
static_assert(sizeof(native_cpufreq_rec) == 32, "cpufreq record");
enum {kCpuFreqRing = 32768};   // BootDiagExport.c CpuFreqRing

namespace {
constexpr uint64_t kDomainBase[3] = {0x17d91000, 0x17d92000, 0x17d93000};
constexpr unsigned kDomainCpus[3] = {3, 4, 1};
constexpr uint64_t kL3Base = 0x17d90000;
constexpr uint64_t kWindowSize = 0x1000;
constexpr uint64_t kRscBase = 0x17a20000ULL, kRscSize = 0x10000ULL;
constexpr uint32_t kRscTcsOffset = 0xd00u;
constexpr unsigned kRscSharedTcs = 2u; // Shared with AudioProbe via AppsSmmuLock
constexpr uint64_t kCmdDbBase = 0x81c60000ULL, kCmdDbSize = 0x20000ULL;
constexpr uint32_t kRegEnable = 0x0, kRegDomainState = 0x20, kRegDcvsCtrl = 0xb0, kRegFreqLut = 0x100, kRegIntrClr = 0x308, kRegPerfState = 0x320;
constexpr uint32_t kIntrClrLmh = 1u << 2; // qcom-cpufreq-hw GT_IRQ_STATUS = BIT(2)
constexpr uint32_t kRegL3Vote = 0x90;
constexpr unsigned kLutEntries = 40;
constexpr uint32_t kXoKHz = 19200;        // bi_tcxo_div2
constexpr uint32_t kGpllHalfKHz = 300000; // GPLL0 600 MHz / CLK_HW_DIV 2
constexpr unsigned kDomainFirstCpu[3] = {0, 3, 7};

struct Window {
    IOMemoryMap *map;
    uintptr_t va;
    int voted;          // level written, -1 none
    uint32_t votedKHz;
    uint32_t preKHz;    // domain state the first time it read enabled, before the vote
};
Window gDomain[3], gL3;
unsigned gMode;
uint32_t gCapKHz;
IOLock *gLock;

uint32_t rd32(uintptr_t base, uint32_t reg) {return *reinterpret_cast<volatile uint32_t *>(base + reg);}
void wr32(uintptr_t base, uint32_t reg, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}
uint32_t lutKHz(uint32_t row) {return (row >> 30) ? kXoKHz * (row & 0xff) : kGpllHalfKHz;}

// Highest non-turbo LUT level (at or below the cap when one is set); the table ends at two equal frequencies.
int pickLevel(uintptr_t va, bool turboMatters, uint32_t *khzOut, unsigned *rowsOut) {
    int best = -1; uint32_t bestKHz = 0, prev = 0; unsigned rows = 0;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        uint32_t row = rd32(va, kRegFreqLut + i * 4);
        uint32_t khz = lutKHz(row);
        if (i > 0 && khz == prev) break;
        rows = i + 1;
        prev = khz;
        if (turboMatters && ((row >> 16) & 7) == 1) continue;
        if (gCapKHz && khz > gCapKHz) continue;
        if (khz >= bestKHz) {best = (int)i; bestKHz = khz;}
    }
    if (khzOut) *khzOut = bestKHz;
    if (rowsOut) *rowsOut = rows;
    return best;
}

bool mapWindow(Window &w, uint64_t base) {
    IODeviceMemory *memory = IODeviceMemory::withRange(base, kWindowSize);
    w.map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (memory) memory->release();
    w.va = w.map ? static_cast<uintptr_t>(w.map->getVirtualAddress()) : 0;
    w.voted = -1;
    return w.va != 0;
}

void voteDomain(unsigned d) {
    Window &w = gDomain[d];
    uint32_t khz = 0;
    int level = pickLevel(w.va, true, &khz, nullptr);
    if (level < 0) return;
    w.preKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
    wr32(w.va, kRegPerfState, (uint32_t)level);
    if (rd32(w.va, kRegDcvsCtrl) & 1)
        for (unsigned c = 1; c < kDomainCpus[d]; ++c) wr32(w.va, kRegPerfState + c * 4, (uint32_t)level);
    w.voted = level;
    w.votedKHz = khz;
}

struct Levels;
static volatile bool gDisplayPowered = true;
static volatile uint32_t gGovWakeSeq;
static volatile uint32_t gGovWiWakeSeq;
static volatile uint32_t gGovWiPendingMask;
extern "C" void nuwa_cpufreq_wake_wi(uint32_t sev);
extern "C" volatile uint32_t nuwa_touch_tap_seq __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_touch_scroll_seq __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_touch_heavy_enter_seq __attribute__((weak_import));
extern "C" volatile uint64_t nuwa_touch_heavy_enter_ns __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_touch_scroll_heavy __attribute__((weak_import));
extern "C" volatile uint32_t nuwa_touch_scroll_active __attribute__((weak_import));
extern "C" volatile uint64_t nuwa_gpu_force_rail_until_ns;
volatile uint64_t nuwa_gpu_force_rail_until_ns = 0ULL;
static volatile uint64_t gPowerkeyBoostUntilNs = 0ULL;
static inline void extendGpuForceRail(uint64_t nowNs, uint64_t durNs) {
    const uint64_t target = nowNs + durNs;
    uint64_t cur = __atomic_load_n(&nuwa_gpu_force_rail_until_ns, __ATOMIC_RELAXED);
    while (target > cur) {
        if (__atomic_compare_exchange_n(&nuwa_gpu_force_rail_until_ns, &cur, target, false,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED)) break;
    }
}
extern "C" void nuwa_cpufreq_powerkey_boost(void) {
    uint64_t nowNs = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    const uint64_t target = nowNs + NUWA_HYPEROS_POWERKEY_BOOST_NS;
    uint64_t cur = __atomic_load_n(&gPowerkeyBoostUntilNs, __ATOMIC_RELAXED);
    while (target > cur) {
        if (__atomic_compare_exchange_n(&gPowerkeyBoostUntilNs, &cur, target, false,
                                        __ATOMIC_RELEASE, __ATOMIC_RELAXED)) break;
    }
    __atomic_fetch_add(&gGovWakeSeq, 1u, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gGovWakeSeq);
}
static volatile uint32_t gGovWantInputWake;
static struct nuwa_wi_frame_tracker gNuwaWiTracker = {};
static volatile uint32_t gNuwaUiQuantumExpiries = 0u;
static volatile uint32_t gNuwaWiBoostEn = 1u;
static volatile uint64_t gNuwaLastWiRushWakeNs = 0ULL;
static volatile uint64_t gNuwaLastWiOverrunWakeNs = 0ULL;
static volatile uint64_t gNuwaWiRushUntilNs = 0ULL;

static inline void atomicMaxU64(volatile uint64_t *dst, uint64_t val)
{
    uint64_t cur = __atomic_load_n(dst, __ATOMIC_RELAXED);
    while (val > cur) {
        if (__atomic_compare_exchange_n(dst, &cur, val, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
            break;
        }
    }
}

static void nuwa_perfctl_wi_notify(perfcontrol_state_t /*unused*/,
                                   perfcontrol_work_interval_t wi)
{
    if (!wi || __atomic_load_n(&gNuwaWiBoostEn, __ATOMIC_RELAXED) == 0u) return;
    if (__atomic_load_n(&nuwa_sched_panel_dark, __ATOMIC_ACQUIRE) != 0u) return;
    const int slot = nuwa_wi_classify_interactive(wi->create_flags);
    if (slot < 0) return;
    uint64_t nowNs = 0ULL;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    uint64_t startNs = 0ULL, finishNs = 0ULL, deadlineNs = 0ULL;
    if (wi->start != 0ULL) absolutetime_to_nanoseconds(wi->start, &startNs);
    if (wi->finish != 0ULL) absolutetime_to_nanoseconds(wi->finish, &finishNs);
    if (wi->deadline != 0ULL) absolutetime_to_nanoseconds(wi->deadline, &deadlineNs);
    const uint64_t frameTs = (finishNs != 0ULL) ? finishNs : nowNs;
    const bool contRun = nuwa_wi_frame_run_update(&gNuwaWiTracker, slot, frameTs);
    const bool halfRush = nuwa_wi_is_half_frame_rush(startNs, frameTs, deadlineNs);
    const bool overrun = nuwa_wi_is_overrun(startNs, frameTs, deadlineNs);
    const uint64_t tbCur = __atomic_load_n(&nuwa_sched_touch_boost_until_ns, __ATOMIC_ACQUIRE);
    const bool touchActive = (tbCur != 0ULL && nowNs < tbCur);
    bool shouldWake = false;
    if (nuwa_wi_should_rush(slot, contRun, halfRush, touchActive)) {
        atomicMaxU64(&gNuwaWiRushUntilNs, nowNs + NUWA_WI_RUSH_BOOST_NS);
        shouldWake = true;
    }
    if (nuwa_wi_should_boost_overrun(slot, contRun, overrun, touchActive)) {
        atomicMaxU64(&nuwa_wi_overrun_until_ns, nowNs + NUWA_WI_OVERRUN_BOOST_NS);
        atomicMaxU64(&nuwa_sched_touch_boost_until_ns, nowNs + NUWA_WI_TOUCH_BOOST_NS);
        __atomic_fetch_add(&nuwa_wi_overruns, 1u, __ATOMIC_RELAXED);
        shouldWake = true;
    }
    if (shouldWake) {
        /* P0-3: separate per-severity throttles so Overrun ALWAYS punches through Rush's 8 ms limit. */
        uint64_t lastRush = __atomic_load_n(&gNuwaLastWiRushWakeNs, __ATOMIC_RELAXED);
        uint64_t lastOvr = __atomic_load_n(&gNuwaLastWiOverrunWakeNs, __ATOMIC_RELAXED);
        if (nuwa_cpufreq_wi_rate_allow(nowNs, &lastRush, &lastOvr, overrun ? 1 : 0)) {
            if (overrun) {
                __atomic_store_n(&gNuwaLastWiOverrunWakeNs, lastOvr, __ATOMIC_RELAXED);
                nuwa_cpufreq_wake_wi(NUWA_CPUFREQ_WAKE_WI_OVERRUN);
            } else {
                __atomic_store_n(&gNuwaLastWiRushWakeNs, lastRush, __ATOMIC_RELAXED);
                nuwa_cpufreq_wake_wi(NUWA_CPUFREQ_WAKE_WI_RUSH);
            }
            if (&nuwa_gpu_dcvs_wake) nuwa_gpu_dcvs_wake();
        }
    }
}

static void nuwa_perfctl_state_update(perfcontrol_event event,
                                      uint32_t /*cpu_id*/,
                                      uint64_t /*timestamp*/,
                                      uint32_t /*flags*/,
                                      struct perfcontrol_thread_data *thr_data,
                                      void * /*unused*/)
{
    if (event == QUANTUM_EXPIRY && thr_data != nullptr &&
        thr_data->perfctl_class >= PERFCONTROL_CLASS_USER_INITIATED) {
        __atomic_fetch_add(&gNuwaUiQuantumExpiries, 1u, __ATOMIC_RELAXED);
    }
}

static struct sched_perfcontrol_callbacks gNuwaPerfctlCbs = {
    .version = SCHED_PERFCONTROL_CALLBACKS_VERSION_7,
    .work_interval_notify = nuwa_perfctl_wi_notify,
    .state_update = nuwa_perfctl_state_update,
};
static uint8_t gL3Index[kLutEntries];
static uint32_t gL3KHz[kLutEntries];
static unsigned gL3Count;
static bool gL3Ready;

void buildL3Levels() {
    if (gL3Ready || !gL3.va || !(rd32(gL3.va, kRegEnable) & 1)) return;
    gL3Count = 0;
    uint32_t prev = 0;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        const uint32_t row = rd32(gL3.va, kRegFreqLut + i * 4), khz = lutKHz(row);
        if (i > 0 && khz == prev) break;
        prev = khz;
        if (gCapKHz && khz > gCapKHz) continue;
        unsigned at = gL3Count;
        while (at > 0 && gL3KHz[at - 1] > khz) {gL3KHz[at] = gL3KHz[at - 1]; gL3Index[at] = gL3Index[at - 1]; --at;}
        gL3KHz[at] = khz; gL3Index[at] = (uint8_t)i; ++gL3Count;
    }
    if (gL3Count) gL3Ready = true;
}

void voteL3Tier(unsigned tier) {
    buildL3Levels();
    if (!gL3Ready || !gL3Count) return;
    const unsigned slot = tier == 0 ? 0u : (tier == 1 ? gL3Count / 2u : gL3Count - 1u);
    const int level = (int)gL3Index[slot];
    if (gL3.voted == level) return;
    wr32(gL3.va, kRegL3Vote, (uint32_t)level);
    gL3.voted = level;
    gL3.votedKHz = gL3KHz[slot];
}

void voteL3() {
    uint32_t khz = 0;
    int level = pickLevel(gL3.va, false, &khz, nullptr);
    if (level < 0) return;
    wr32(gL3.va, kRegL3Vote, (uint32_t)level);
    gL3.voted = level;
    gL3.votedKHz = khz;
}

void refreshRow() {
    char *out = native_cpufreq_row;
    const size_t cap = sizeof(native_cpufreq_row);
    unsigned n = (unsigned)snprintf(out, cap, "CPUFREQ");
    for (unsigned d = 0; d < 3 && n < cap; ++d) {
        Window &w = gDomain[d];
        if (!w.va) {n += (unsigned)snprintf(out + n, cap - n, " d%u:nomap", d); continue;}
        uint32_t enable = rd32(w.va, kRegEnable) & 1, state = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz / 1000;
        if (w.voted >= 0)
            n += (unsigned)snprintf(out + n, cap - n, " d%u:e%u c%u v%d@%u pre%u", d, enable, state, w.voted, w.votedKHz / 1000,
                                    w.preKHz / 1000);
        else
            n += (unsigned)snprintf(out + n, cap - n, " d%u:e%u c%u p%u", d, enable, state, rd32(w.va, kRegPerfState));
    }
    if (n < cap) {
        if (!gL3.va) snprintf(out + n, cap - n, " L3:nomap");
        else if (gL3.voted >= 0) snprintf(out + n, cap - n, " L3:e%u v%d@%u", rd32(gL3.va, kRegEnable) & 1, gL3.voted, gL3.votedKHz / 1000);
        else snprintf(out + n, cap - n, " L3:e%u", rd32(gL3.va, kRegEnable) & 1);
    }
}

// Mode 4: the governor.
constexpr int kCpuDomain[] = {0, 0, 0, 1, 1, 1, 1, 2};
constexpr unsigned kCpus = sizeof kCpuDomain / sizeof kCpuDomain[0];
struct Levels {
    unsigned count;
    uint8_t index[kLutEntries];   // LUT rows in ascending frequency, non-turbo, within the floor and the cap
    uint32_t khz[kLutEntries];
    bool hasBoost;
    uint8_t boostIndex;
    uint32_t boostKHz;
};
Levels gLevels[3];
uint32_t gFloorKHz;
uint32_t gEFloorKHz = 768000;
unsigned gBoostMs, gFrameMs, gFramePct, gPrimeFramePct;
bool gHidBoost = true;
bool gD0HidBoost = true;
bool gBoostEnabled;
bool gMemBcmEnabled = true;
bool gCpuFreqLog = false;
bool gPsciActiveWfi = true;
bool gThermalLegacy = false;
bool gEShedEnabled = true;
unsigned gGoldShedMode = 1u;
bool gD2ShedTurbo = false;
uint32_t gAppliedRecMask = SHENG_CPU_MASK_ALL;
uint32_t gD1LmhCapKHz = 2323200u;
int gMemThermalActive = 0;
int32_t gBoostMaxMc = 75000, gBoostResumeMc = 72000;
bool gBoostThermalLatched[3];
constexpr int32_t kThermalNone = (-2147483647 - 1);

struct BcmInfo {
    uint32_t address, unit;
    uint16_t width;
    uint8_t vcd;
    bool found;
};
struct MemBcmState {
    IOMemoryMap *rscMap;
    uintptr_t rscVa;
    QcomRscLayout layout;
    BcmInfo mc0, sh0, acv;
    bool ready;
    bool inFlight;
    unsigned inFlightCmds;
    uint64_t inFlightStartNs;
    uint32_t pendingTier, pendingMc0, pendingSh0, pendingAcv;
    uint32_t tier, mc0Vote, sh0Vote, acvVote, sends, timeouts, fails;
};
MemBcmState gMemBcm;

// Published independently of the diagnostic ring. Only the sampler touches EPSS; readers copy under gLock.
struct DomainSnapshot {
    uint32_t mapped, enabled, ready, stateKHz, voteKHz, voteValid;
    uint32_t lutMinKHz, lutMaxKHz, minKHz, maxKHz, busyPm;
    uint32_t boostKHz, boostActive;
};
struct L3Snapshot {
    uint32_t mapped, enabled, voteValid, voteKHz, lutMinKHz, lutMaxKHz;
};
struct MemBcmSnapshot {
    uint32_t enabled, ready, tier, mc0Vote, sh0Vote, acvVote, mc0Unit, sh0Unit, sends;
};
struct CpuSnapshot {
    uint64_t sequence, sampleNs, intervalNs;
    uint32_t mode, busyValid, flags, cpuBusyPm[kCpus];
    DomainSnapshot domain[3];
    L3Snapshot l3;
    MemBcmSnapshot memBcm;
};
struct LutBounds {uint32_t minKHz, maxKHz; bool read;};
LutBounds gLutBounds[3], gL3LutBounds;
sheng_cpufreq_lut_snapshot gRawLutSnapshot;
static_assert(sizeof(sheng_cpufreq_lut_domain) == 200 && sizeof(sheng_cpufreq_lut_snapshot) == 616, "CPU LUT snapshot ABI v2");
CpuSnapshot gSnapshot;
uint64_t gSnapshotSequence;
IOLock *gSnapshotLock; // Release-published after the probe has initialized gLock and the first sample.

void snapshotBegin(uint64_t t, uint64_t intervalNs, const uint32_t *cpuBusy, uint32_t flags) {
    gSnapshot = {};
    gSnapshot.sequence = ++gSnapshotSequence;
    absolutetime_to_nanoseconds(t, &gSnapshot.sampleNs);
    gSnapshot.intervalNs = intervalNs;
    gSnapshot.mode = gMode;
    gSnapshot.busyValid = cpuBusy != nullptr;
    gSnapshot.flags = flags;
    if (cpuBusy) for (unsigned c = 0; c < kCpus; ++c) gSnapshot.cpuBusyPm[c] = cpuBusy[c];
}

void captureRawLut(unsigned d) {
    sheng_cpufreq_lut_domain &raw = gRawLutSnapshot.domain[d];
    if (raw.flags & SHENG_CPUFREQ_LUT_FLAG_CAPTURED) return;
    raw.first_cpu = kDomainFirstCpu[d];
    raw.cpu_count = kDomainCpus[d];
    raw.register_base = kDomainBase[d];
    raw.sample_ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &raw.sample_ns);
    raw.flags = SHENG_CPUFREQ_LUT_FLAG_CAPTURED | SHENG_CPUFREQ_LUT_FLAG_ENABLED;
    raw.duplicate_frequency_index = SHENG_CPUFREQ_LUT_NO_DUPLICATE_INDEX;
    uint32_t previousKHz = 0;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        const uint32_t row = rd32(gDomain[d].va, kRegFreqLut + i * 4);
        const uint32_t khz = lutKHz(row);
        raw.row[i] = row;
        raw.row_count = i + 1;
        if (i && khz == previousKHz &&
            raw.duplicate_frequency_index == SHENG_CPUFREQ_LUT_NO_DUPLICATE_INDEX) {
            raw.duplicate_frequency_index = i;
            raw.flags |= SHENG_CPUFREQ_LUT_FLAG_DUPLICATE_FREQUENCY;
        }
        previousKHz = khz;
    }
    raw.row_count = kLutEntries;
}

void snapshotDomain(unsigned d, bool enabled, bool ready, uint32_t busyPm) {
    Window &w = gDomain[d];
    DomainSnapshot &s = gSnapshot.domain[d];
    s.mapped = w.va != 0;
    s.enabled = enabled;
    s.ready = enabled && ready;
    LutBounds &bounds = gLutBounds[d];
    if (enabled) captureRawLut(d);
    if (enabled && !bounds.read) {
        const sheng_cpufreq_lut_domain &raw = gRawLutSnapshot.domain[d];
        const unsigned rows = raw.duplicate_frequency_index == SHENG_CPUFREQ_LUT_NO_DUPLICATE_INDEX
            ? raw.row_count : raw.duplicate_frequency_index;
        for (unsigned i = 0; i < rows; ++i) {
            const uint32_t row = raw.row[i], khz = lutKHz(row);
            if (((row >> 16) & 7) == 1) continue;
            if (!bounds.minKHz || khz < bounds.minKHz) bounds.minKHz = khz;
            if (khz > bounds.maxKHz) bounds.maxKHz = khz;
        }
        bounds.read = true;
    }
    s.lutMinKHz = bounds.minKHz; s.lutMaxKHz = bounds.maxKHz;
    if (gLevels[d].count) {
        s.minKHz = gLevels[d].khz[0]; s.maxKHz = gLevels[d].khz[gLevels[d].count - 1];
    }
    s.boostKHz = gLevels[d].hasBoost ? gLevels[d].boostKHz : 0;
    s.boostActive = enabled && gLevels[d].hasBoost && w.voted >= 0 && w.voted == gLevels[d].boostIndex;
    s.busyPm = busyPm;
    if (!enabled) return;
    s.stateKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
    s.voteValid = w.voted >= 0;
    if (s.voteValid) s.voteKHz = w.votedKHz;
}

void snapshotL3() {
    L3Snapshot &s = gSnapshot.l3;
    s.mapped = gL3.va != 0;
    if (!gL3.va) return;
    const bool enabled = (rd32(gL3.va, kRegEnable) & 1) != 0;
    s.enabled = enabled;
    if (enabled && !gL3LutBounds.read) {
        uint32_t prev = 0;
        for (unsigned i = 0; i < kLutEntries; ++i) {
            const uint32_t row = rd32(gL3.va, kRegFreqLut + i * 4), khz = lutKHz(row);
            if (i > 0 && khz == prev) break;
            prev = khz;
            if (!gL3LutBounds.minKHz || khz < gL3LutBounds.minKHz) gL3LutBounds.minKHz = khz;
            if (khz > gL3LutBounds.maxKHz) gL3LutBounds.maxKHz = khz;
        }
        gL3LutBounds.read = true;
    }
    s.lutMinKHz = gL3LutBounds.minKHz;
    s.lutMaxKHz = gL3LutBounds.maxKHz;
    if (enabled) {
        s.voteValid = gL3.voted >= 0;
        if (s.voteValid) s.voteKHz = gL3.votedKHz;
    }
}

void snapshotMemBcm() {
    MemBcmSnapshot &s = gSnapshot.memBcm;
    s.enabled = gMemBcmEnabled ? 1u : 0u;
    s.ready = gMemBcm.ready ? 1u : 0u;
    s.tier = gMemBcm.tier;
    s.mc0Vote = gMemBcm.mc0Vote;
    s.sh0Vote = gMemBcm.sh0Vote;
    s.acvVote = gMemBcm.acvVote;
    s.mc0Unit = gMemBcm.mc0.unit;
    s.sh0Unit = gMemBcm.sh0.unit;
    s.sends = gMemBcm.sends;
}

uint32_t mmioLe32(uintptr_t base, size_t off) {
    const uint32_t w = rd32(base, (uint32_t)(off & ~3u));
    const unsigned shift = (unsigned)((off & 3u) * 8u);
    if (!shift) return w;
    return (w >> shift) | (rd32(base, (uint32_t)((off & ~3u) + 4u)) << (32u - shift));
}

uint16_t mmioLe16(uintptr_t base, size_t off) { return (uint16_t)(mmioLe32(base, off) & 0xffffu); }

bool findCmdDbBcm(uintptr_t dbVa, size_t bytes, const char *name, BcmInfo &out) {
    out = {};
    if (!dbVa || bytes < 144 || mmioLe32(dbVa, 4) != QCOM_CMD_DB_MAGIC) return false;
    uint8_t id[8] = {};
    for (unsigned i = 0; i < 8 && name[i]; ++i) id[i] = (uint8_t)name[i];
    const uint32_t idLo = (uint32_t)id[0] | ((uint32_t)id[1] << 8) | ((uint32_t)id[2] << 16) | ((uint32_t)id[3] << 24);
    const uint32_t idHi = (uint32_t)id[4] | ((uint32_t)id[5] << 8) | ((uint32_t)id[6] << 16) | ((uint32_t)id[7] << 24);
    for (unsigned s = 0; s < 8; ++s) {
        const size_t slave = 8u + 16u * s;
        if (!mmioLe16(dbVa, slave)) break;
        const size_t heads = 144u + mmioLe16(dbVa, slave + 2);
        const size_t data = 144u + mmioLe16(dbVa, slave + 4);
        const size_t count = mmioLe16(dbVa, slave + 6);
        if (heads > bytes || count * 24u > bytes - heads) return false;
        for (size_t e = 0; e < count; ++e) {
            const size_t entry = heads + 24u * e;
            if (mmioLe32(dbVa, entry) != idLo || mmioLe32(dbVa, entry + 4) != idHi) continue;
            const uint32_t addr = mmioLe32(dbVa, entry + 16);
            const size_t auxLen = mmioLe16(dbVa, entry + 20);
            const size_t auxAt = data + mmioLe16(dbVa, entry + 22);
            if (!addr || auxLen < 8 || auxAt > bytes || auxLen > bytes - auxAt) return false;
            out.address = addr;
            out.unit = mmioLe32(dbVa, auxAt);
            out.width = mmioLe16(dbVa, auxAt + 4);
            out.vcd = (uint8_t)(mmioLe16(dbVa, auxAt + 6) & 0xffu);
            out.found = true;
            return true;
        }
    }
    return false;
}

uint32_t computeBcmVote(uint64_t kBps, const BcmInfo &bcm) {
    if (!kBps) return 0;
    const uint64_t unit = bcm.unit ? bcm.unit : 1000u;
    const uint64_t num = unit >= 100000u ? kBps * 1000ull : kBps;
    uint64_t v = (num + unit - 1u) / unit;
    if (v < 1u) v = 1u;
    if (v > 0x3fffu) v = 0x3fffu;
    return (uint32_t)v;
}

uint32_t encodeBcmCmd(uint32_t voteX, uint32_t voteY, bool commit = true) {
    const uint32_t cbit = commit ? (1u << 30) : 0u;
    const uint32_t valid = (voteX || voteY) ? (1u << 29) : 0u;
    return cbit | valid | ((voteX & 0x3fffu) << 14) | (voteY & 0x3fffu);
}

void initMemBcm() {
    if (!gMemBcmEnabled || gMemBcm.ready) return;
    IODeviceMemory *dbMem = IODeviceMemory::withRange(kCmdDbBase, kCmdDbSize);
    IOMemoryMap *dbMap = dbMem ? dbMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (dbMem) dbMem->release();
    if (!dbMap) return;
    const uintptr_t dbVa = static_cast<uintptr_t>(dbMap->getVirtualAddress());
    const bool okMc0 = findCmdDbBcm(dbVa, kCmdDbSize, "MC0", gMemBcm.mc0);
    const bool okSh0 = findCmdDbBcm(dbVa, kCmdDbSize, "SH0", gMemBcm.sh0);
    (void)findCmdDbBcm(dbVa, kCmdDbSize, "ACV", gMemBcm.acv);
    dbMap->release();
    if (!okMc0 && !okSh0) return;
    IODeviceMemory *rscMem = IODeviceMemory::withRange(kRscBase, kRscSize);
    gMemBcm.rscMap = rscMem ? rscMem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (rscMem) rscMem->release();
    if (!gMemBcm.rscMap) return;
    gMemBcm.rscVa = static_cast<uintptr_t>(gMemBcm.rscMap->getVirtualAddress());
    gMemBcm.layout = qcom_rsc_layout(rd32(gMemBcm.rscVa, 0));
    if (sm8550_apps_smmu_lock && sm8550_apps_smmu_unlock) {
        AppsSmmuLock tcsInitOwner;
        if (tcsInitOwner.ready()) {
            /* Shared TCS 2 never enables RSC_DRV_IRQ_ENABLE bit 2 (#60 D4). */
            wr32(gMemBcm.rscVa, kRscTcsOffset, rd32(gMemBcm.rscVa, kRscTcsOffset) & ~(1u << kRscSharedTcs));
        }
    }
    gMemBcm.ready = true;
}

static uint64_t bcmNowNs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

bool memBcmTcsComplete(unsigned cmdCount) {
    const uint32_t tcsBit = 1u << kRscSharedTcs;
    if (rd32(gMemBcm.rscVa, kRscTcsOffset + gMemBcm.layout.irq_status) & tcsBit) return true;
    const uint32_t base = gMemBcm.layout.tcs_stride * kRscSharedTcs;
    if (!(rd32(gMemBcm.rscVa, kRscTcsOffset + base + gMemBcm.layout.status) & 1u)) return false;
    const uint32_t cmdStatusOff = gMemBcm.layout.cmd_data + 4u;
    for (unsigned c = 0; c < cmdCount; ++c) {
        const uint32_t cmdBase = base + gMemBcm.layout.cmd_stride * c;
        if (!(rd32(gMemBcm.rscVa, kRscTcsOffset + cmdBase + cmdStatusOff) & (1u << 16))) return false;
    }
    return cmdCount > 0;
}

void reclaimMemBcmInFlight() {
    if (!gMemBcm.ready || !gMemBcm.rscVa || !gMemBcm.inFlight) return;
    static uint64_t sLastBusyWarnNs = 0ULL;
    const bool completed = memBcmTcsComplete(gMemBcm.inFlightCmds);
    const uint64_t nowNs = bcmNowNs();
    const uint64_t elapsed = (nowNs >= gMemBcm.inFlightStartNs) ? (nowNs - gMemBcm.inFlightStartNs) : 0ULL;
    const uint32_t base = gMemBcm.layout.tcs_stride * kRscSharedTcs;
    const uint32_t tcsStatus = completed ? 1u : rd32(gMemBcm.rscVa, kRscTcsOffset + base + gMemBcm.layout.status);
    bool shouldWarn = false;
    const enum nuwa_tcs_reclaim_action act = nuwa_mem_bcm_reclaim_decide(
        completed, elapsed, tcsStatus, sLastBusyWarnNs, nowNs, &shouldWarn);
    if (act == NUWA_TCS_RECLAIM_WAIT) return;
    if (act == NUWA_TCS_RECLAIM_STILL_BUSY_KEEP_LOCK) {
        if (shouldWarn) {
            sLastBusyWarnNs = nowNs;
            printf("[nuwa-cpufreq] memBcm TCS busy after %llu ms (st=0x%x), keeping AppsSmmuLock\n",
                   (unsigned long long)(elapsed / 1000000ull), tcsStatus);
        }
        return;
    }
    if (act == NUWA_TCS_RECLAIM_FINISH_TIMEOUT_IDLE) {
        ++gMemBcm.timeouts;
        ++gMemBcm.fails;
        printf("[nuwa-cpufreq] memBcm TCS timeout after %llu ms (hw idle st=0x%x to=%u), releasing AppsSmmuLock\n",
               (unsigned long long)(elapsed / 1000000ull), tcsStatus, gMemBcm.timeouts);
    }
    QcomRpmhWrite writes[16];
    const unsigned m = qcom_rpmh_finish(&gMemBcm.layout, kRscSharedTcs, writes, 16);
    for (unsigned i = 0; i < m; ++i) wr32(gMemBcm.rscVa, kRscTcsOffset + writes[i].offset, writes[i].value);
    if (act == NUWA_TCS_RECLAIM_FINISH_OK) {
        gMemBcm.tier = gMemBcm.pendingTier;
        gMemBcm.mc0Vote = gMemBcm.pendingMc0;
        gMemBcm.sh0Vote = gMemBcm.pendingSh0;
        gMemBcm.acvVote = gMemBcm.pendingAcv;
        ++gMemBcm.sends;
    }
    gMemBcm.inFlight = false;
    gMemBcm.inFlightCmds = 0;
    gMemBcm.inFlightStartNs = 0;
    if (sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
}

bool applyMemBcmTier(uint32_t tier) {
    if (!gMemBcm.ready || !gMemBcm.rscVa || tier > 2) return false;
    reclaimMemBcmInFlight();
    if (gMemBcm.inFlight) return false;
    static constexpr uint64_t kTierKBps[3] = {0ull, 34400000ull, 68800000ull};
    const uint64_t kBps = tier < 3 ? kTierKBps[tier] : kTierKBps[2];
    uint32_t addrs[3] = {}, vals[3] = {}, voteX[3] = {}, voteY[3] = {};
    uint8_t vcds[3] = {};
    bool fixed[3] = {};
    unsigned count = 0;
    uint32_t mc0Vote = 0, sh0Vote = 0, acvVote = 0;
    if (gMemBcm.sh0.found) {
        sh0Vote = computeBcmVote(kBps, gMemBcm.sh0);
        addrs[count] = gMemBcm.sh0.address;
        vcds[count] = gMemBcm.sh0.vcd;
        voteX[count] = sh0Vote;
        voteY[count] = sh0Vote;
        ++count;
    }
    if (gMemBcm.mc0.found) {
        mc0Vote = computeBcmVote(kBps, gMemBcm.mc0);
        addrs[count] = gMemBcm.mc0.address;
        vcds[count] = gMemBcm.mc0.vcd;
        voteX[count] = mc0Vote;
        voteY[count] = mc0Vote;
        ++count;
    }
    if (gMemBcm.acv.found) {
        /* #62 Bug 1: Tier 1 (34.4 GB/s) must NOT assert ACV=8 perfmode; only Tier 2 (68.8 GB/s). */
        acvVote = nuwa_cpufreq_acv_vote(tier);
        addrs[count] = gMemBcm.acv.address;
        vcds[count] = gMemBcm.acv.vcd;
        voteY[count] = acvVote;
        fixed[count] = true;
        ++count;
    }
    if (!count) return false;
    for (unsigned j = 0; j < count; ++j) {
        const bool commit = (j + 1u == count) || (vcds[j] != vcds[j + 1u]);
        if (fixed[j]) {
            vals[j] = (commit ? (1u << 30) : 0u) | (voteY[j] ? ((1u << 29) | (voteY[j] & 0x3fffu)) : 0u);
        } else {
            vals[j] = encodeBcmCmd(voteX[j], voteY[j], commit);
        }
    }
    AppsSmmuLock tcsOwner;
    if (!tcsOwner.ready()) return false;
    wr32(gMemBcm.rscVa, kRscTcsOffset, rd32(gMemBcm.rscVa, kRscTcsOffset) & ~(1u << kRscSharedTcs));
    QcomRpmhWrite writes[16];
    const unsigned n = qcom_rpmh_active_request(&gMemBcm.layout, kRscSharedTcs, addrs, vals, count, writes, 16);
    if (!n) return false;
    for (unsigned i = 0; i < n; ++i) wr32(gMemBcm.rscVa, kRscTcsOffset + writes[i].offset, writes[i].value);
    gMemBcm.inFlight = true;
    gMemBcm.inFlightCmds = count;
    gMemBcm.inFlightStartNs = bcmNowNs();
    gMemBcm.pendingTier = tier;
    gMemBcm.pendingMc0 = mc0Vote;
    gMemBcm.pendingSh0 = sh0Vote;
    gMemBcm.pendingAcv = acvVote;
    tcsOwner.transfer();
    bool done = memBcmTcsComplete(count);
    for (unsigned spins = 0; !done && spins < NUWA_MEM_BCM_FAST_PROBE_SPINS; ++spins) {
        IODelay(NUWA_MEM_BCM_FAST_PROBE_STEP_US);
        done = memBcmTcsComplete(count);
    }
    if (!done) {
        /* Async-first: keep gMemBcm.inFlight=true + AppsSmmuLock; next govThread tick
         * reclaims via reclaimMemBcmInFlight() without blocking govThread for 10 ms. */
        return false;
    }
    reclaimMemBcmInFlight();
    return true;
}

uint8_t levelIndex(const Levels &l, unsigned at) {return at < l.count ? l.index[at] : l.boostIndex;}
uint32_t levelKHz(const Levels &l, unsigned at) {return at < l.count ? l.khz[at] : l.boostKHz;}

bool boostAdmitted(unsigned d, uint64_t nowNs, uint32_t stateKHz, uint32_t votedKHz,
                   const ShengThermalBoostSnapshot *cachedSnap = nullptr, bool cachedValid = false) {
    ShengThermalBoostSnapshot snap = {};
    if (cachedSnap) {
        if (!cachedValid) {
            gBoostThermalLatched[d] = true;
            return false;
        }
        snap = *cachedSnap;
    } else {
        if (!sheng_thermal_boost_snapshot(&snap)) {
            gBoostThermalLatched[d] = true;
            return false;
        }
    }
    const uint64_t periodNs = (uint64_t)snap.period_ms * 1000000ull;
    const uint64_t maxAgeNs = periodNs * 3ull > 1000000000ull ? periodNs * 3ull : 1000000000ull;
    if (!sheng_thermal_snapshot_fresh(snap.sample_count, snap.sample_ns, nowNs, maxAgeNs)) {
        gBoostThermalLatched[d] = true;
        return false;
    }
    const int32_t mc = snap.cpu_mc[d];
    if (mc == kThermalNone) return false;
    if (snap.pressure_level >= 3u) {
        gBoostThermalLatched[d] = true;
        return false;
    }
    if (gThermalLegacy) {
        if (snap.over_any) {
            gBoostThermalLatched[d] = true;
            return false;
        }
        if (snap.lmh_pending[d] != 0) {
            if (snap.lmh_pending[d] == 1 && gDomain[d].va) wr32(gDomain[d].va, kRegIntrClr, kIntrClrLmh);
            gBoostThermalLatched[d] = true;
            return false;
        }
        if (stateKHz && votedKHz && stateKHz * 5 < votedKHz * 4) {
            gBoostThermalLatched[d] = true;
            return false;
        }
    } else {
        if (gMemThermalActive || (snap.mem_mc != kThermalNone && snap.mem_mc >= 80000)) return false;
        if (snap.lmh_pending[d] == 1u) {
            if (gDomain[d].va) wr32(gDomain[d].va, kRegIntrClr, kIntrClrLmh);
            return false;
        }
        if (stateKHz && votedKHz && (uint64_t)stateKHz * 100ull < (uint64_t)votedKHz * 88ull) return false;
    }
    if (mc >= gBoostMaxMc) {
        gBoostThermalLatched[d] = true;
        return false;
    }
    if (gBoostThermalLatched[d]) {
        if (mc > gBoostResumeMc) return false;
        gBoostThermalLatched[d] = false;
    }
    return true;
}

uint32_t thermalCapPercent(int32_t mc, bool overAny) {
    if (mc == kThermalNone) return 100u;
    if (mc >= 85000) return 50u;
    if (mc >= 70000) return 100u - (uint32_t)(((uint64_t)(mc - 70000) * 45ull) / 15000ull);
    return overAny ? 75u : 100u;
}

void buildLevels(unsigned d) {
    Levels &l = gLevels[d];
    l.count = 0;
    l.hasBoost = false;
    l.boostIndex = 0;
    l.boostKHz = 0;
    uint32_t prev = 0;
    unsigned rows = 0;
    uint32_t lastRow = 0, lastKHz = 0;
    for (unsigned i = 0; i < kLutEntries; ++i) {
        const uint32_t row = rd32(gDomain[d].va, kRegFreqLut + i * 4), khz = lutKHz(row);
        if (i > 0 && khz == prev) break;
        prev = khz;
        rows = i + 1;
        lastRow = row;
        lastKHz = khz;
        if (((row >> 16) & 7) == 1 || (gCapKHz && khz > gCapKHz)) continue;
        unsigned at = l.count;
        while (at > 0 && l.khz[at - 1] > khz) {l.khz[at] = l.khz[at - 1]; l.index[at] = l.index[at - 1]; --at;}
        l.khz[at] = khz; l.index[at] = (uint8_t)i; ++l.count;
    }
    unsigned first = 0;
    while (first + 1 < l.count && l.khz[first] < gFloorKHz) ++first;
    for (unsigned i = first; i < l.count; ++i) {l.khz[i - first] = l.khz[i]; l.index[i - first] = l.index[i];}
    l.count -= first;
    if (rows > 0 && l.count > 0 && ((lastRow >> 16) & 7) == 1 &&
        (!gCapKHz || lastKHz <= gCapKHz) && lastKHz > l.khz[l.count - 1]) {
        l.hasBoost = true;
        l.boostIndex = (uint8_t)(rows - 1);
        l.boostKHz = lastKHz;
    }
}

void setLevel(unsigned d, unsigned at) {
    Window &w = gDomain[d];
    const uint32_t level = levelIndex(gLevels[d], at);
    wr32(w.va, kRegPerfState, level);
    if (rd32(w.va, kRegDcvsCtrl) & 1)
        for (unsigned c = 1; c < kDomainCpus[d]; ++c) wr32(w.va, kRegPerfState + c * 4, level);
    w.voted = (int)level;
    w.votedKHz = levelKHz(gLevels[d], at);
    if (&nuwa_trace_event_export) {
        nuwa_trace_event_export(2u, 1u, (uint32_t)((d << 16) | (level & 0xffffu)), w.votedKHz);
    }
}

void governorThread(void *, wait_result_t) {
    uint64_t lastIdle[kCpus] = {}, lastT = mach_absolute_time();
    for (unsigned c = 0; c < kCpus; ++c) lastIdle[c] = sheng_cpu_idle_mach((int)c);
    unsigned cur[3] = {};
    uint64_t downNs[3] = {}, quietNs[3] = {};
    bool ready[3] = {};
    uint64_t boostAbs = 0, boostEnd = 0;
    nanoseconds_to_absolutetime((uint64_t)gBoostMs * 1000000, &boostAbs);
    auto hidActivity = [&]() -> uint32_t {
        uint32_t count = native_hid_input_events[6];
        if (gHidBoost) {
            count += native_hid_input_events[4] + native_hid_input_events[5];
        }
        return count;
    };
    auto gpuSubmitCount = [&]() -> uint32_t {
        return native_adreno_method_stats[5][0] + native_adreno_method_stats[19][0] +
               native_adreno_method_stats[21][0] +
               (&native_legacy_swapstat ? native_legacy_swapstat[9] : 0u);
    };
    uint32_t hidCount = hidActivity();
    uint64_t frameAbs = 0, frameEnd = 0;
    nanoseconds_to_absolutetime((uint64_t)gFrameMs * 1000000, &frameAbs);
    uint32_t submits = gpuSubmitCount();
    uint64_t lastSubmitNs = 0;
    bool haveSubmit = false;
    uint64_t winNs = 0, khzNs[3] = {}, busyNs[3] = {};
    uint32_t changes[3] = {};
    uint32_t full[3] = {}, late[3] = {};
    uint64_t fullVote[3] = {}, fullState[3] = {};
    uint32_t memTier = 0;
    uint64_t memDownNs = 0;
    uint64_t lastTouchEdgeNs = 0;
    uint64_t boostEndedAtNs = 0ULL;
    uint32_t idleBoostWindows = 0;
    uint64_t prevUfsReads = 0, prevUfsReadBytes = 0;
    struct nuwa_launch_boost_state sLaunchSt = {};
    uint32_t seenWiSeq = 0u, activeWiSev = NUWA_CPUFREQ_WAKE_NONE;
    bool fastPoll = false, idlePoll = false, prevBoost = false;
    ShengThermalBoostSnapshot lastValidTsnap = {};
    bool haveLastValidTsnap = false;
    uint64_t d1ClipHoldNs = 0, d1ActiveHoldNs = 0, psciStaticIdleNs = 0, displayStaticIdleNs = 0;
    int appliedPsciMode = -1;
    bool spiParked = false;
    sheng_gold_shed_state goldShedSt = {};
    struct nuwa_prime_park_state primeParkSt = {};
    uint32_t curRecMask = SHENG_CPU_MASK_ALL;
    for (;;) {
        const bool dispSleep = !__atomic_load_n(&gDisplayPowered, __ATOMIC_ACQUIRE);
        const uint32_t sleepMs = nuwa_mem_bcm_gov_sleep_cap_ms(
            gMemBcm.inFlight ? 1 : 0,
            dispSleep ? 3000u : (fastPoll ? 8u : (idlePoll ? 40u : 16u)));
        if (dispSleep) {
            const uint32_t seenWake = __atomic_load_n(&gGovWakeSeq, __ATOMIC_ACQUIRE);
            assert_wait_timeout((event_t)&gGovWakeSeq, THREAD_UNINT, sleepMs, kMillisecondScale);
            if (__atomic_load_n(&gGovWakeSeq, __ATOMIC_ACQUIRE) != seenWake ||
                __atomic_load_n(&gDisplayPowered, __ATOMIC_ACQUIRE)) {
                clear_wait(current_thread(), THREAD_AWAKENED);
            } else {
                thread_block(THREAD_CONTINUE_NULL);
            }
        } else if (!prevBoost && boostAbs) {
            const uint32_t seenWake = __atomic_load_n(&gGovWakeSeq, __ATOMIC_ACQUIRE);
            __atomic_store_n(&gGovWantInputWake, 1u, __ATOMIC_SEQ_CST);
            if (hidActivity() != hidCount) {
                __atomic_store_n(&gGovWantInputWake, 0u, __ATOMIC_RELEASE);
            } else {
                assert_wait_timeout((event_t)&gGovWakeSeq, THREAD_UNINT, sleepMs, kMillisecondScale);
                if (__atomic_load_n(&gGovWakeSeq, __ATOMIC_ACQUIRE) != seenWake || hidActivity() != hidCount) {
                    clear_wait(current_thread(), THREAD_AWAKENED);
                } else {
                    thread_block(THREAD_CONTINUE_NULL);
                }
                __atomic_store_n(&gGovWantInputWake, 0u, __ATOMIC_RELEASE);
            }
        } else {
            /* P0-3: interruptible boost-time wait using atomic pending bitmask (preserves concurrent Overrun). */
            const uint32_t curMask = __atomic_load_n(&gGovWiPendingMask, __ATOMIC_ACQUIRE);
            if (!nuwa_cpufreq_wi_should_wake_mask(curMask, activeWiSev)) {
                assert_wait_timeout((event_t)&gGovWakeSeq, THREAD_UNINT, sleepMs, kMillisecondScale);
                const uint32_t postMask = __atomic_load_n(&gGovWiPendingMask, __ATOMIC_ACQUIRE);
                if (!__atomic_load_n(&gDisplayPowered, __ATOMIC_ACQUIRE) ||
                    nuwa_cpufreq_wi_should_wake_mask(postMask, activeWiSev)) {
                    clear_wait(current_thread(), THREAD_AWAKENED);
                } else {
                    thread_block(THREAD_CONTINUE_NULL);
                }
            }
        }
        seenWiSeq = __atomic_load_n(&gGovWiWakeSeq, __ATOMIC_ACQUIRE);
        (void)__atomic_exchange_n(&gGovWiPendingMask, 0u, __ATOMIC_ACQ_REL);
        {
            uint64_t wakeChkNs = 0ULL;
            absolutetime_to_nanoseconds(mach_absolute_time(), &wakeChkNs);
            const uint64_t curOvr = __atomic_load_n(&nuwa_wi_overrun_until_ns, __ATOMIC_ACQUIRE);
            const uint64_t curRush = __atomic_load_n(&gNuwaWiRushUntilNs, __ATOMIC_ACQUIRE);
            if (curOvr != 0ULL && wakeChkNs < curOvr) activeWiSev = NUWA_CPUFREQ_WAKE_WI_OVERRUN;
            else if (curRush != 0ULL && wakeChkNs < curRush) activeWiSev = NUWA_CPUFREQ_WAKE_WI_RUSH;
            else activeWiSev = NUWA_CPUFREQ_WAKE_NONE;
        }
        (void)seenWiSeq;
        const uint64_t t = mach_absolute_time(), dt = t - lastT;
        lastT = t;
        if (!dt) continue;
        const bool hasGestureSyms = (&nuwa_touch_tap_seq != nullptr) && (&nuwa_touch_scroll_seq != nullptr);
        static uint32_t sPrevTapSeq = 0u, sPrevScrollSeq = 0u, sPrevHeavyEnterSeq = 0u;
        static uint64_t sTapBoostUntilNs = 0ULL, sScrollBoostUntilNs = 0ULL, sScrollEndedAtNs = 0ULL;
        static bool sWasScroll = false;
        static uint32_t sScrollHeavyLatched = 0u;
        const uint32_t nowHid = hidActivity();
        uint64_t nowNsEdge = 0ULL;
        absolutetime_to_nanoseconds(t, &nowNsEdge);
        if (hasGestureSyms) {
            const uint32_t curTap = __atomic_load_n(&nuwa_touch_tap_seq, __ATOMIC_ACQUIRE);
            const uint32_t curScr = __atomic_load_n(&nuwa_touch_scroll_seq, __ATOMIC_ACQUIRE);
            if (curTap != sPrevTapSeq) {
                sPrevTapSeq = curTap;
                sTapBoostUntilNs = nowNsEdge + NUWA_HYPEROS_TAP_BOOST_NS;
                lastTouchEdgeNs = nowNsEdge;
                idleBoostWindows = 0u;
            }
            if (curScr != sPrevScrollSeq) {
                sPrevScrollSeq = curScr;
                if (t >= boostEnd) native_cpufreq_boosts = native_cpufreq_boosts + 1;
                boostEnd = t + boostAbs;
                sScrollBoostUntilNs = nowNsEdge + (uint64_t)gBoostMs * 1000000ULL;
                sScrollHeavyLatched = (&nuwa_touch_scroll_heavy &&
                                       __atomic_load_n(&nuwa_touch_scroll_heavy, __ATOMIC_ACQUIRE)) ? 1u : 0u;
                lastTouchEdgeNs = nowNsEdge;
                idleBoostWindows = 0u;
            }
            /* P1-5: consume independent heavy_enter_seq edge (fires on LIGHT->HEAVY even when sWasScroll==true). */
            if (&nuwa_touch_heavy_enter_seq) {
                const uint32_t curHeavySeq = __atomic_load_n(&nuwa_touch_heavy_enter_seq, __ATOMIC_ACQUIRE);
                if (curHeavySeq != sPrevHeavyEnterSeq) {
                    sPrevHeavyEnterSeq = curHeavySeq;
                    sScrollHeavyLatched = 1u;
                    const uint64_t heavyTs = (&nuwa_touch_heavy_enter_ns)
                        ? __atomic_load_n(&nuwa_touch_heavy_enter_ns, __ATOMIC_ACQUIRE) : nowNsEdge;
                    const uint64_t anchorTs = (heavyTs != 0ULL && heavyTs <= nowNsEdge) ? heavyTs : nowNsEdge;
                    if (nuwa_heavy_edge_deadline_ns(anchorTs, nowNsEdge, NUWA_HYPEROS_GPU_RAIL_SCROLL_NS) > nowNsEdge) {
                        extendGpuForceRail(anchorTs, NUWA_HYPEROS_GPU_RAIL_SCROLL_NS);
                    }
                    const uint64_t scrollUntil = anchorTs + (uint64_t)gBoostMs * 1000000ULL;
                    if (scrollUntil > sScrollBoostUntilNs) sScrollBoostUntilNs = scrollUntil;
                    lastTouchEdgeNs = anchorTs;
                    idleBoostWindows = 0u;
                }
            }
            hidCount = nowHid;
        } else if (boostAbs && nowHid != hidCount) {
            hidCount = nowHid;
            if (t >= boostEnd) native_cpufreq_boosts = native_cpufreq_boosts + 1;
            boostEnd = t + boostAbs;
            sScrollBoostUntilNs = nowNsEdge + (uint64_t)gBoostMs * 1000000ULL;
            sScrollHeavyLatched = 1u;
            absolutetime_to_nanoseconds(t, &lastTouchEdgeNs);
            idleBoostWindows = 0u;
        }
        if (frameAbs) {
            const uint32_t now = gpuSubmitCount();
            if (now != submits) {
                uint64_t nowNs = 0;
                absolutetime_to_nanoseconds(t, &nowNs);
                submits = now;
                if (haveSubmit && nowNs >= lastSubmitNs && (nowNs - lastSubmitNs) <= 64000000ull) {
                    if (t >= frameEnd) native_cpufreq_frame[0] = native_cpufreq_frame[0] + 1;
                    frameEnd = t + frameAbs;
                }
                lastSubmitNs = nowNs;
                haveSubmit = true;
            }
        }
        const bool displayOn = __atomic_load_n(&gDisplayPowered, __ATOMIC_ACQUIRE);
        uint64_t nowNsGov = 0ULL;
        absolutetime_to_nanoseconds(t, &nowNsGov);
        /* Hoist per-CPU utilization sampling BEFORE qexp window, idle fallback, and memBcm tier decisions. */
        uint64_t busy[3] = {};
        uint32_t cpuBusy[kCpus] = {};
        for (unsigned c = 0; c < kCpus; ++c) {
            const uint64_t idle = sheng_cpu_idle_mach((int)c), di = idle - lastIdle[c];
            lastIdle[c] = idle;
            const uint64_t b = di >= dt ? 0 : (dt - di) * 1000 / dt;
            cpuBusy[c] = (uint32_t)b;
        }
        for (unsigned d = 0; d < 3; ++d) {
            busy[d] = nuwa_cpufreq_cluster_util_pm(cpuBusy, kDomainFirstCpu[d], kDomainCpus[d]);
        }
        uint32_t sumBusy = 0;
        for (unsigned c = 0; c < kCpus; ++c) sumBusy += cpuBusy[c];
        const bool stBusy = displayOn && nuwa_cpufreq_single_thread_busy((uint32_t)busy[1], (uint32_t)busy[2]) != 0;
        const uint32_t qexp = __atomic_exchange_n(&gNuwaUiQuantumExpiries, 0u, __ATOMIC_RELAXED);
        static struct nuwa_qexp_window sQexpWin = {};
        static uint64_t sQexpBoostUntilNs = 0ULL;
        const bool qexpBurst = nuwa_qexp_window_step_ns(
            &sQexpWin, nowNsGov, qexp, displayOn ? 1 : 0, (uint32_t)busy[1], (uint32_t)busy[2]) != 0;
        if (qexpBurst) {
            sQexpBoostUntilNs = nowNsGov + NUWA_CPUFREQ_ACTIVE_DOWN_HOLD_NS;
        }
        const uint64_t wiOvrUntil = __atomic_load_n(&nuwa_wi_overrun_until_ns, __ATOMIC_ACQUIRE);
        const bool wiBoost = nuwa_cpufreq_wi_boost_active(
            displayOn ? 1 : 0,
            (sQexpBoostUntilNs != 0ULL && nowNsGov < sQexpBoostUntilNs) ? 1 : 0,
            (wiOvrUntil != 0ULL && nowNsGov < wiOvrUntil) ? 1 : 0) != 0;
        const uint32_t curPressure = haveLastValidTsnap ? lastValidTsnap.pressure_level : 0u;
        const uint64_t curUfsReads = (&native_data_io_reads)
            ? __atomic_load_n(&native_data_io_reads, __ATOMIC_RELAXED) : 0ULL;
        const uint64_t curUfsBytes = (&native_data_io_read_bytes)
            ? __atomic_load_n(&native_data_io_read_bytes, __ATOMIC_RELAXED) : 0ULL;
        const uint64_t ufsReadDelta = (curUfsReads >= prevUfsReads) ? (curUfsReads - prevUfsReads) : 0ULL;
        const uint64_t ufsByteDelta = (curUfsBytes >= prevUfsReadBytes) ? (curUfsBytes - prevUfsReadBytes) : 0ULL;
        prevUfsReads = curUfsReads;
        prevUfsReadBytes = curUfsBytes;
        const int uiActiveForLaunch = (displayOn && (t < frameEnd || (haveSubmit && nowNsGov >= lastSubmitNs && (nowNsGov - lastSubmitNs) <= 100000000ULL))) ? 1 : 0;
        const enum nuwa_launch_boost_level launchLvl = nuwa_cpufreq_launch_boost_step(
            &sLaunchSt, nowNsGov, lastTouchEdgeNs, uiActiveForLaunch,
            ufsReadDelta, ufsByteDelta, displayOn ? 1 : 0, curPressure);
        static enum nuwa_launch_boost_level sPrevLaunchLvl = NUWA_LAUNCH_NONE;
        const bool ufsColdBoost = (launchLvl >= NUWA_LAUNCH_STAGE1);
        const bool launchDdrOnly = (launchLvl == NUWA_LAUNCH_DDR_ONLY);
        if (launchLvl == NUWA_LAUNCH_STAGE1 && sPrevLaunchLvl < NUWA_LAUNCH_STAGE1) {
            extendGpuForceRail(nowNsGov, NUWA_LAUNCH_STAGE1_NS);
        } else if (launchLvl == NUWA_LAUNCH_STAGE2 && sPrevLaunchLvl < NUWA_LAUNCH_STAGE2) {
            extendGpuForceRail(nowNsGov, NUWA_HYPEROS_GPU_RAIL_LAUNCH_NS);
        }
        sPrevLaunchLvl = launchLvl;
        const uint64_t pkUntil = __atomic_load_n(&gPowerkeyBoostUntilNs, __ATOMIC_ACQUIRE);
        const bool powerkeyActive = displayOn && pkUntil != 0ULL && nowNsGov < pkUntil;
        const bool tapActive = displayOn && sTapBoostUntilNs != 0ULL && nowNsGov < sTapBoostUntilNs;
        const bool scrollActive = displayOn && (sScrollBoostUntilNs != 0ULL && nowNsGov < sScrollBoostUntilNs);
        const enum nuwa_touch_boost_mode touchMode = scrollActive
            ? (sScrollHeavyLatched ? NUWA_TOUCH_SCROLL_HEAVY : NUWA_TOUCH_SCROLL_LIGHT)
            : (tapActive ? NUWA_TOUCH_TAP : NUWA_TOUCH_NONE);
        if (!displayOn) {
            sScrollEndedAtNs = 0ULL;
            sWasScroll = false;
            sScrollHeavyLatched = 0u;
            __atomic_store_n(&nuwa_gpu_force_rail_until_ns, 0ULL, __ATOMIC_RELEASE);
        } else if (sWasScroll && !scrollActive) {
            sScrollEndedAtNs = nowNsGov;
            sScrollHeavyLatched = 0u;
        }
        sWasScroll = scrollActive;
        const uint64_t sinceScrollEndNs = (scrollActive || sScrollEndedAtNs == 0ULL || nowNsGov < sScrollEndedAtNs)
            ? UINT64_MAX : (nowNsGov - sScrollEndedAtNs);
        const bool framing = displayOn && t < frameEnd;
        const bool boost = displayOn && (scrollActive || powerkeyActive || wiBoost || ufsColdBoost);
        const bool wasBoost = prevBoost;
        prevBoost = boost;
        if (!displayOn) {
            boostEndedAtNs = 0ULL;
        } else if (wasBoost && !boost) {
            boostEndedAtNs = nowNsGov;
        }
        const uint64_t sinceTouchEndNs = sinceScrollEndNs;
        (void)boostEndedAtNs;
        const uint64_t wiRushUntil = __atomic_load_n(&gNuwaWiRushUntilNs, __ATOMIC_ACQUIRE);
        const bool wiRushActive = displayOn && wiRushUntil != 0ULL && nowNsGov < wiRushUntil;
        static struct nuwa_video_tracker sVidTrk = {0u, 0u, 0ULL};
        const uint32_t vSess = (&vt_host_sessions) ? __atomic_load_n(&vt_host_sessions, __ATOMIC_RELAXED) : 0u;
        const uint32_t vFrames = (&vt_host_frames_out) ? __atomic_load_n(&vt_host_frames_out, __ATOMIC_RELAXED) : 0u;
        const uint32_t videoActive = displayOn ? nuwa_video_active_step(&sVidTrk, vSess, vFrames, nowNsGov) : 0u;
        if (!displayOn) {
            __atomic_store_n(&nuwa_sched_touch_boost_until_ns, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&nuwa_sched_compute_burst_until_ns, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&nuwa_wi_overrun_until_ns, 0ULL, __ATOMIC_RELEASE);
            __atomic_store_n(&gNuwaWiRushUntilNs, 0ULL, __ATOMIC_RELEASE);
            sQexpBoostUntilNs = 0ULL;
        } else if (boost) {
            /* Anchor WI/Prime touch boost strictly to real input/overrun edges (no per-tick snowball). */
            const bool isEdge = (!wasBoost) || qexpBurst;
            const uint64_t curTb = __atomic_load_n(&nuwa_sched_touch_boost_until_ns, __ATOMIC_RELAXED);
            const uint64_t nextTb = nuwa_pwr_sched_boost_edge(curTb, nowNsGov, isEdge ? 1u : 0u, 0u);
            if (nextTb != curTb) __atomic_store_n(&nuwa_sched_touch_boost_until_ns, nextTb, __ATOMIC_RELEASE);
        }
        bool frameIdle250ms = true;
        if (displayOn) {
            uint64_t nowNsChk = 0;
            absolutetime_to_nanoseconds(t, &nowNsChk);
            /* Filter sparse ~10 Hz home-screen clock icon redraws (iola1999 §4.2): only treat
             * frames as active when consecutive flips/submits are <= 50 ms apart or boosted. */
            static uint32_t sPrevDispFlips = 0;
            static uint64_t sLastDispFlipNs = 0;
            static uint64_t sLastActiveDispNs = 0;
            if (&native_legacy_last_display_wait) {
                const uint64_t dispWait = __atomic_load_n(&native_legacy_last_display_wait, __ATOMIC_RELAXED);
                if (dispWait) {
                    uint64_t waitNs = 0;
                    absolutetime_to_nanoseconds(dispWait, &waitNs);
                    if (waitNs != sLastDispFlipNs) {
                        if (sLastDispFlipNs && waitNs >= sLastDispFlipNs && (waitNs - sLastDispFlipNs) <= 50000000ull) {
                            sLastActiveDispNs = waitNs;
                        }
                        sLastDispFlipNs = waitNs;
                    }
                }
            }
            (void)sPrevDispFlips;
            const uint64_t actDispAgeNs = (sLastActiveDispNs && nowNsChk >= sLastActiveDispNs)
                ? (nowNsChk - sLastActiveDispNs) : UINT64_MAX;
            const uint64_t subAgeNs = (haveSubmit && nowNsChk >= lastSubmitNs) ? (nowNsChk - lastSubmitNs) : UINT64_MAX;
            const uint64_t minFlipAgeNs = actDispAgeNs < subAgeNs ? actDispAgeNs : subAgeNs;
            const uint32_t peakBigPm = (uint32_t)(busy[1] > busy[2] ? busy[1] : busy[2]);
            if (busy[1] < NUWA_PWR_STATIC_BUSY_PM && busy[2] < NUWA_PWR_STATIC_BUSY_PM) {
                if (idleBoostWindows < 1000u) ++idleBoostWindows;
            } else {
                idleBoostWindows = 0u;
            }
            /* #62 Bug 2: wire dead nuwa_pwr_should_cut_boost() to release stalled touch boost tails early. */
            if (t < boostEnd && lastTouchEdgeNs != 0ULL && nowNsChk >= lastTouchEdgeNs &&
                nuwa_pwr_should_cut_boost(nowNsChk - lastTouchEdgeNs, minFlipAgeNs, peakBigPm, idleBoostWindows)) {
                boostEnd = t;
                const uint64_t curTb = __atomic_load_n(&nuwa_sched_touch_boost_until_ns, __ATOMIC_RELAXED);
                const uint64_t cutTb = nuwa_pwr_sched_boost_edge(curTb, nowNsChk, 0u, 1u);
                if (cutTb != curTb) __atomic_store_n(&nuwa_sched_touch_boost_until_ns, cutTb, __ATOMIC_RELEASE);
            }
            const bool activeSub = (t < frameEnd);
            frameIdle250ms = !boost && !activeSub && !stBusy &&
                             (actDispAgeNs >= NUWA_CPUFREQ_FRAME_IDLE_NS) &&
                             (subAgeNs >= NUWA_CPUFREQ_FRAME_IDLE_NS || !framing);
        }
        /* Arm sustained compute burst gate after >= 40 ms continuous bright P/Prime saturation. */
        static uint64_t sSatNs = 0ULL;
        if (displayOn && (busy[1] >= 850u || busy[2] >= 800u)) {
            uint64_t dtSatNs = 0ULL;
            absolutetime_to_nanoseconds(dt, &dtSatNs);
            sSatNs += dtSatNs;
            if (sSatNs >= 40000000ULL) {
                __atomic_store_n(&nuwa_sched_compute_burst_until_ns,
                                 nowNsGov + NUWA_WI_COMPUTE_BURST_NS, __ATOMIC_RELEASE);
            }
        } else {
            sSatNs = 0ULL;
        }
        const bool heavyFraming = sheng_cpufreq_heavy_framing(
            (framing && !videoActive) ? 1 : 0, boost ? 1 : 0, (uint32_t)busy[1], (uint32_t)busy[2], sumBusy) != 0;
        const bool quietIdle = nuwa_cpufreq_quiet_idle(
            displayOn ? 1 : 0, boost ? 1 : 0, heavyFraming ? 1 : 0, frameIdle250ms ? 1 : 0, videoActive) != 0;
        if (heavyFraming) native_cpufreq_frame[1] = native_cpufreq_frame[1] + 1;
        uint64_t ns = 0;
        absolutetime_to_nanoseconds(dt, &ns);
        winNs += ns;
        native_cpufreq_rec rec = {};
        rec.abs = t;
        rec.flags = (boost ? 1 : 0) | (heavyFraming ? 2 : 0);
        IOLockLock(gLock);
        snapshotBegin(t, ns, cpuBusy, rec.flags);
        ShengThermalBoostSnapshot tsnap = {};
        const bool tsnapHave = sheng_thermal_boost_snapshot(&tsnap);
        uint64_t thermNowNs = gSnapshot.sampleNs;
        if (tsnapHave) {
            uint64_t afterNs = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &afterNs);
            if (afterNs > thermNowNs) thermNowNs = afterNs;
        }
        const bool tsnapFresh = tsnapHave && sheng_thermal_snapshot_fresh(tsnap.sample_count, tsnap.sample_ns, thermNowNs, 2000000000ull);
        if (tsnapFresh) {
            lastValidTsnap = tsnap;
            haveLastValidTsnap = true;
            sheng_thermal_mem_update(&gMemThermalActive, tsnap.mem_mc);
        }
        const ShengThermalBoostSnapshot *capSnap = tsnapFresh ? &tsnap : (haveLastValidTsnap ? &lastValidTsnap : nullptr);
        int32_t pHotMc = kThermalNone;
        if (capSnap) {
            if (capSnap->cpu_mc[1] != kThermalNone) pHotMc = capSnap->cpu_mc[1];
            if (capSnap->cpu_mc[2] != kThermalNone && (pHotMc == kThermalNone || capSnap->cpu_mc[2] > pHotMc)) pHotMc = capSnap->cpu_mc[2];
        }
        bool pLmhActive = false;
        bool d2ClippedNow = false;
        bool d2SevereClip = false;
        bool d2Stage2Clip = false;
        for (unsigned pd = 1; pd < 3; ++pd) {
            if (!gDomain[pd].va || !ready[pd] || busy[pd] < 700 || gDomain[pd].voted < 0) continue;
            const uint32_t pState = (rd32(gDomain[pd].va, kRegDomainState) & 0xff) * kXoKHz;
            if (pState && gDomain[pd].votedKHz && (uint64_t)pState * 100ull < (uint64_t)gDomain[pd].votedKHz * 92ull)
                pLmhActive = true;
            if (pd == 2 && gLevels[2].count > 0 && busy[2] >= 750) {
                const uint32_t nonTurbo = gLevels[2].khz[gLevels[2].count - 1];
                const uint32_t d2Ref = gDomain[2].votedKHz < nonTurbo ? gDomain[2].votedKHz : nonTurbo;
                if ((pState && d2Ref && (uint64_t)pState * 100ull < (uint64_t)d2Ref * 98ull) ||
                    (tsnapFresh && tsnap.lmh_pending[2] == 1u))
                    d2ClippedNow = true;
                if (pState && d2Ref && (uint64_t)pState * 100ull < (uint64_t)d2Ref * 92ull)
                    d2SevereClip = true;
                if (pState && d2Ref && (uint64_t)pState * 100ull < (uint64_t)d2Ref * 87ull)
                    d2Stage2Clip = true;
            }
        }
        if (d2ClippedNow) d1ClipHoldNs = 200000000ull;
        else d1ClipHoldNs = d1ClipHoldNs > ns ? d1ClipHoldNs - ns : 0;
        const bool d2Clipped = d2ClippedNow || d1ClipHoldNs > 0;
        if (heavyFraming && busy[2] >= 500u) d1ActiveHoldNs = 250000000ull;
        else d1ActiveHoldNs = d1ActiveHoldNs > ns ? d1ActiveHoldNs - ns : 0;
        const uint32_t d1EffD2Busy = (heavyFraming && d1ActiveHoldNs > 0 && busy[2] < 500u) ? 500u : (uint32_t)busy[2];
        unsigned d1HotCores = 0;
        uint32_t d1SumBusy = 0u;
        for (unsigned c = 3; c <= 6; ++c) {
            d1SumBusy += cpuBusy[c];
            if (cpuBusy[c] >= 750u) ++d1HotCores;
        }
        const bool armInitDone = __atomic_load_n(&armcpu_cpu_init_completed, __ATOMIC_ACQUIRE) != 0;
        const bool schedReady = displayOn && ready[0] && ready[1] && ready[2] && kCpus == 8 && armInitDone;
        const uint32_t wantGoldRecMask = sheng_gold_shed_update_ex(
            &goldShedSt, gThermalLegacy ? 0u : gGoldShedMode, schedReady ? 1 : 0,
            heavyFraming ? 1 : 0, (uint32_t)busy[2],
            d2Clipped ? 1 : 0, d2Stage2Clip ? 1 : 0, d1HotCores,
            capSnap ? capSnap->pressure_level : 0u, ns, d1SumBusy);
        uint32_t d1MaxBusy = 0u;
        for (unsigned c = 3; c <= 6; ++c) {
            if (cpuBusy[c] > d1MaxBusy) d1MaxBusy = cpuBusy[c];
        }
        const uint32_t gpuBusyPct = __atomic_load_n(&nuwa_gpu_busy_pct, __ATOMIC_RELAXED);
        const bool computeBurstActive = __atomic_load_n(&nuwa_sched_compute_burst_until_ns, __ATOMIC_ACQUIRE) > nowNsGov;
        const bool wiOvrActive = wiOvrUntil != 0ULL && nowNsGov < wiOvrUntil;
        const bool primeParked = nuwa_prime_park_update(
            &primeParkSt, !gThermalLegacy, schedReady, displayOn,
            (ufsColdBoost || powerkeyActive || touchMode == NUWA_TOUCH_SCROLL_HEAVY),
            computeBurstActive, wiOvrActive,
            scrollActive, heavyFraming, (uint32_t)busy[2],
            d1MaxBusy, d1SumBusy, gpuBusyPct, ns);
        const uint32_t wantRecMask = nuwa_prime_park_combine_mask(wantGoldRecMask, primeParked);
        if (capSnap) {
            uint32_t minCpuCapPct = 100u;
            for (unsigned cd = 0; cd < 3; ++cd) {
                const uint32_t cp = gThermalLegacy
                    ? thermalCapPercent(capSnap->cpu_mc[cd], capSnap->over_any != 0)
                    : sheng_thermal_domain_cap_pct(cd, capSnap->cpu_mc[cd], pHotMc,
                        capSnap->pressure_level, pLmhActive ? 1 : 0, gEShedEnabled ? 1 : 0, gMemThermalActive);
                if (cp > 0u && cp < minCpuCapPct) minCpuCapPct = cp;
            }
            const int32_t gmc = capSnap->gpu_mc;
            uint32_t gpuLvl = 8u;
            if (gmc == kThermalNone) {
                gpuLvl = 5u; /* D7 (#60): GPU-only failsafe when GPU TSENS missing */
            } else if (gmc >= 88000 || capSnap->pressure_level >= 4u) {
                gpuLvl = 4u;
            } else if (gmc >= 84000 || capSnap->pressure_level >= 3u) {
                gpuLvl = 6u;
            } else if (gmc >= 80000) {
                gpuLvl = 7u; /* D7 (#60): decoupled from CPU pHotMc */
            }
            __atomic_store_n(&nuwa_therm_cpu_cap_pct, minCpuCapPct, __ATOMIC_RELAXED);
            __atomic_store_n(&nuwa_therm_gpu_max_lvl, gpuLvl, __ATOMIC_RELAXED);
        }
        bool anyLevelChanged = false;
        for (unsigned d = 0; d < 3; ++d) {
            Window &w = gDomain[d];
            if (!w.va || !(rd32(w.va, kRegEnable) & 1)) {
                snapshotDomain(d, false, false, (uint32_t)busy[d]);
                continue;
            }
            Levels &l = gLevels[d];
            if (!ready[d]) {
                buildLevels(d);
                if (!l.count) {snapshotDomain(d, true, false, (uint32_t)busy[d]); continue;}
                w.preKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
                cur[d] = l.count - 1;
                setLevel(d, cur[d]);
                anyLevelChanged = true;
                ready[d] = true;
            }
            const unsigned nonTurboMax = l.count - 1;
            const uint32_t curKHz = levelKHz(l, cur[d]);
            const uint32_t stateKHz = (rd32(w.va, kRegDomainState) & 0xff) * kXoKHz;
            unsigned want = nonTurboMax;
            const uint32_t need = nuwa_cpufreq_ramp_need_khz(curKHz, (uint32_t)busy[d]);
            if (need < 0xffffffffu) {
                want = 0;
                while (want + 1 < l.count && l.khz[want] < need) ++want;
                if (d == 0 && !gThermalLegacy && heavyFraming && !d2Clipped && !d2SevereClip && !pLmhActive && busy[0] >= 500u) {
                    while (want + 1 < l.count && l.khz[want] < 1344000u) ++want;
                }
            }
            if (busy[d] >= 500 && cur[d] <= l.count) {
                volatile uint32_t *th = &native_cpufreq_throttle[d * 3];
                th[0] = th[0] + 1;
                if (stateKHz && stateKHz * 5 < curKHz * 4) {
                    th[1] = th[1] + 1;
                    if (!th[2] || stateKHz / 1000 < th[2]) th[2] = stateKHz / 1000;
                }
                if (busy[d] >= 900 && stateKHz) {
                    ++full[d];
                    if (cur[d] + 1 < l.count) ++late[d];
                    fullVote[d] += curKHz / 1000;
                    fullState[d] += stateKHz / 1000;
                }
            }
            /* Step 1: Gentle iola1999 K90 touch start (60%) + 50% half-frame rush (40 ms);
             * genuine heavyFraming keeps gFramePct headroom so blurred widgets stay smooth (#62). */
            const bool rushOrOvr = wiRushActive || wiOvrActive;
            if (heavyFraming && (d > 0 || gThermalLegacy) && !(d == 2u && primeParked)) {
                uint32_t floorPct = (!gThermalLegacy && d == 2) ? gPrimeFramePct : gFramePct;
                if (!boost && busy[d] < (d == 2u ? 200u : 400u) && floorPct > (d == 2u ? 82u : 72u)) {
                    floorPct = (d == 2u ? 82u : 72u);
                }
                while (want + 1 < l.count && (uint64_t)l.khz[want] * 100 < (uint64_t)l.khz[nonTurboMax] * floorPct) ++want;
            }
            if (nuwa_cpufreq_should_apply_d0_floor(d)) {
                if (gEFloorKHz && l.khz[nonTurboMax] >= 1500000 && (!quietIdle || busy[0] >= 200u)) {
                    while (want + 1 < l.count && l.khz[want] < gEFloorKHz) ++want;
                }
                const uint32_t hFloor = nuwa_cpufreq_hyperos_floor_khz(
                    d, touchMode, powerkeyActive ? 1 : 0, ufsColdBoost ? 1 : 0,
                    heavyFraming ? 1 : 0, rushOrOvr ? 1 : 0,
                    displayOn ? 1 : 0, 0, l.khz[nonTurboMax], sinceTouchEndNs);
                if (hFloor > 0u) {
                    while (want + 1 < l.count && l.khz[want] < hFloor) ++want;
                }
            } else if (!(d == 2u && primeParked)) {
                const uint32_t hFloor = nuwa_cpufreq_hyperos_floor_khz(
                    d, touchMode, powerkeyActive ? 1 : 0, ufsColdBoost ? 1 : 0,
                    heavyFraming ? 1 : 0, rushOrOvr ? 1 : 0,
                    displayOn ? 1 : 0, (d == 2u && primeParked) ? 1 : 0,
                    l.khz[nonTurboMax], sinceTouchEndNs);
                if (hFloor > 0u) {
                    while (want + 1 < l.count && l.khz[want] < hFloor) ++want;
                }
            }
            (void)quietNs[d];
            if (!displayOn) {
                const uint64_t offCap = (uint64_t)l.khz[nonTurboMax] / 2ull;
                if (want > nonTurboMax) want = nonTurboMax;
                while (want > 0 && l.khz[want] > offCap) --want;
            }
            const bool shedCoresQuiet = (goldShedSt.active >= 2u)
                ? (cpuBusy[5] < 50u && cpuBusy[6] < 50u) : (cpuBusy[6] < 50u);
            const bool d2ShedTurboOk = gD2ShedTurbo && goldShedSt.active && !d2Clipped && shedCoresQuiet;
            const bool d2MultiGoldRailBlock = (!gThermalLegacy && d == 2 && gD1LmhCapKHz && heavyFraming &&
                (d2Clipped || (pHotMc != kThermalNone && pHotMc >= 76000)) &&
                ((d1HotCores >= 2u && !d2ShedTurboOk) || (goldShedSt.active && d2Clipped)));
            const bool boostAllowed = displayOn && gBoostEnabled && l.hasBoost &&
                boostAdmitted(d, thermNowNs, stateKHz, w.voted >= 0 ? w.votedKHz : 0, &tsnap, tsnapHave) &&
                !d2MultiGoldRailBlock;
            const uint64_t boostBusyMin = (!gThermalLegacy && d == 2) ? 750ull : 900ull;
            if (boostAllowed && busy[d] >= boostBusyMin)
                want = l.count;
            bool thermalUrgent = false;
            if (capSnap) {
                if (gThermalLegacy) {
                    const uint32_t pct = thermalCapPercent(capSnap->cpu_mc[d], capSnap->over_any != 0);
                    if (pct < 100u) {
                        const uint64_t capKHz = (uint64_t)l.khz[nonTurboMax] * pct / 100ull;
                        if (want > nonTurboMax) want = nonTurboMax;
                        while (want > 0 && l.khz[want] > capKHz) --want;
                    }
                } else {
                    const uint32_t fsPct = nuwa_thermal_cpu_domain_failsafe_pct(
                        d, capSnap->cpu_mc[d], tsnapFresh ? 1 : 0);
                    const uint32_t thermCapKHz = sheng_thermal_domain_cap_khz(
                        d, l.khz[nonTurboMax], gEFloorKHz, capSnap->cpu_mc[d], pHotMc,
                        capSnap->pressure_level, pLmhActive ? 1 : 0, gEShedEnabled ? 1 : 0, gMemThermalActive);
                    const uint32_t fsCapKHz = (uint32_t)(((uint64_t)l.khz[nonTurboMax] * fsPct) / 100ull);
                    const uint32_t capKHz = (fsCapKHz < thermCapKHz) ? fsCapKHz : thermCapKHz;
                    if (capKHz < l.khz[nonTurboMax]) {
                        if (want > nonTurboMax) want = nonTurboMax;
                        while (want > 0 && l.khz[want] > capKHz) --want;
                        if (d == 0 && gEFloorKHz && l.khz[nonTurboMax] >= 1500000) {
                            while (want + 1 < l.count && l.khz[want] < gEFloorKHz) ++want;
                        }
                        if (capSnap->pressure_level >= 3u) thermalUrgent = true;
                    }
                }
            }
            if (d == 0 && !gThermalLegacy && gEShedEnabled) {
                const uint32_t d0Cap = sheng_d0_framing_cap_khz(
                    l.khz[nonTurboMax], gEFloorKHz, 1, heavyFraming ? 1 : 0,
                    d1EffD2Busy, d2Clipped ? 1 : 0, d2SevereClip ? 1 : 0, pLmhActive ? 1 : 0, goldShedSt.active);
                if (d0Cap < l.khz[nonTurboMax]) {
                    const uint32_t prevWant = want;
                    if (want > nonTurboMax) want = nonTurboMax;
                    while (want > 0 && l.khz[want] > d0Cap && (!gEFloorKHz || l.khz[want - 1] >= gEFloorKHz)) --want;
                    if ((want < prevWant || (want < cur[d] && curKHz > d0Cap)) &&
                        (d2Clipped || d2SevereClip || pLmhActive))
                        thermalUrgent = true;
                }
            }
            if (d == 1 && !gThermalLegacy && gD1LmhCapKHz) {
                const uint32_t d1Cap = sheng_d1_lmh_cap_khz(
                    l.khz[nonTurboMax], gD1LmhCapKHz, 1, heavyFraming ? 1 : 0,
                    d1EffD2Busy, d2Clipped ? 1 : 0, d1HotCores, pHotMc, goldShedSt.active);
                if (d1Cap < l.khz[nonTurboMax]) {
                    const uint32_t d1Floor = (goldShedSt.active >= 1u && d2Clipped) ? 2054400u : 2188800u;
                    const uint32_t prevWant = want;
                    if (want > nonTurboMax) want = nonTurboMax;
                    while (want > 0 && l.khz[want] > d1Cap && l.khz[want - 1] >= d1Floor) --want;
                    if (want < prevWant || (want < cur[d] && curKHz > d1Cap)) thermalUrgent = true;
                }
            }
            if (want > cur[d]) {
                cur[d] = want; downNs[d] = 0; setLevel(d, want); ++changes[d]; anyLevelChanged = true;
            } else if (want < cur[d]) {
                downNs[d] += ns;
                const uint64_t downHoldNs = gThermalLegacy
                    ? 64000000ull
                    : nuwa_cpufreq_domain_down_hold_ns(d, displayOn ? 1 : 0,
                        (scrollActive || ufsColdBoost || powerkeyActive) ? 1 : 0,
                        heavyFraming ? 1 : 0, frameIdle250ms ? 1 : 0);
                if ((cur[d] == l.count && !boostAllowed) || thermalUrgent || downNs[d] >= downHoldNs) {
                    cur[d] = want; downNs[d] = 0; setLevel(d, want); ++changes[d]; anyLevelChanged = true;
                }
            } else {
                downNs[d] = 0;
            }
            khzNs[d] += (uint64_t)levelKHz(l, cur[d]) / 1000 * ns;
            busyNs[d] += busy[d] * ns / 10;
            snapshotDomain(d, true, ready[d], (uint32_t)busy[d]);
            rec.vote_mhz[d] = (uint16_t)(levelKHz(l, cur[d]) / 1000);
            rec.state_mhz[d] = (uint16_t)(gSnapshot.domain[d].stateKHz / 1000);
            rec.busy_pm[d] = (uint16_t)busy[d];
        }
        if (anyLevelChanged) refreshRow();
        if (&nuwa_trace_event_export && displayOn &&
            (heavyFraming || boost || framing || busy[1] >= 150u || busy[2] >= 150u)) {
            const uint32_t b12 = (uint32_t)(((busy[1] & 0xffffu) << 16) | (busy[2] & 0xffffu));
            const uint64_t mhzPack =
                ((uint64_t)(gSnapshot.domain[0].stateKHz / 1000u) << 32) |
                ((uint64_t)(gSnapshot.domain[1].stateKHz / 1000u) << 16) |
                (uint64_t)(gSnapshot.domain[2].stateKHz / 1000u);
            nuwa_trace_event_export(2u, 2u, b12, mhzPack);
        }
        uint32_t wantTier = sheng_cpufreq_mem_tier(
            displayOn ? 1 : 0, heavyFraming ? 1 : 0, boost ? 1 : 0,
            (uint32_t)busy[0], (uint32_t)busy[1], (uint32_t)busy[2], sumBusy);
        const uint32_t primeKHzNow = (gLevels[2].count > 0) ? levelKHz(gLevels[2], cur[2]) : 0u;
        const uint32_t ddrPrimeTier = nuwa_cpufreq_ddrprime_min_tier(
            primeKHzNow, (uint32_t)busy[2], primeParked ? 1 : 0, displayOn ? 1 : 0);
        const uint32_t busMinTier = nuwa_cpufreq_hyperos_bus_min_tier(
            touchMode, powerkeyActive ? 1 : 0, (ufsColdBoost && !quietIdle) ? 1 : 0, ddrPrimeTier);
        if (busMinTier > wantTier) wantTier = busMinTier;
        if (launchDdrOnly && wantTier < 1u) wantTier = 1u;
        wantTier = nuwa_pwr_mem_tier_cap(wantTier, videoActive, boost ? 1u : 0u);
        if (pHotMc != kThermalNone) {
            if (pHotMc >= 86000) wantTier = 0u;
            else if (pHotMc >= 80000 && wantTier > 1u) wantTier = 1u;
        }
        if (gL3.va && gMode >= 4) voteL3Tier(wantTier);
        else if (gL3.va && gMode >= 3 && gL3.voted < 0 && (rd32(gL3.va, kRegEnable) & 1)) voteL3();
        snapshotL3();
        snapshotMemBcm();
        if (&sheng_sched_low_power) {
            const uint32_t pLevel = capSnap ? capSnap->pressure_level : 0u;
            const bool wantLp = (pHotMc != kThermalNone && pHotMc >= 78000) || pLevel >= 2u;
            const bool clearLp = (pHotMc == kThermalNone || pHotMc < 74000) && pLevel < 2u;
            const uint32_t curLp = __atomic_load_n(&sheng_sched_low_power, __ATOMIC_RELAXED);
            if (wantLp && !curLp) __atomic_store_n(&sheng_sched_low_power, 1u, __ATOMIC_RELEASE);
            else if (clearLp && curLp) __atomic_store_n(&sheng_sched_low_power, 0u, __ATOMIC_RELEASE);
        }
        IOLockUnlock(gLock);
        if (wantRecMask != curRecMask && armInitDone) {
            sched_perfcontrol_update_recommended_cores(wantRecMask);
            curRecMask = wantRecMask;
            __atomic_store_n(&gAppliedRecMask, curRecMask, __ATOMIC_RELEASE);
        }
        fastPoll = displayOn && (heavyFraming || boost || busy[1] >= 400 || busy[2] >= 350);
        idlePoll = displayOn && !fastPoll && busy[0] < 200 &&
                   quietNs[1] >= 192000000ull && quietNs[2] >= 192000000ull;
        /* Wave 1 #11 Round 3: Always park peripheral SPIs (incl. ADSP IPCC SPI 229) onto CPU 0
         * before allowing secondary cores into PSCI mode=2 power-down; reverse on wake. */
        if (gPsciActiveWfi && &armcpu_psci_idle_control) {
            if (!displayOn) {
                psciStaticIdleNs = 2000000000ULL;
                if (!spiParked && &armcpu_spi_park_to_boot) {
                    armcpu_spi_park_to_boot(1);
                    spiParked = true;
                }
                if (spiParked && appliedPsciMode != 2) {
                    if (armcpu_psci_idle_control(1, 2) == 0) {
                        appliedPsciMode = 2;
                    }
                }
            } else {
                psciStaticIdleNs = 0;
                if (appliedPsciMode != 0) {
                    if (armcpu_psci_idle_control(1, 0) == 0) {
                        appliedPsciMode = 0;
                    }
                }
                if (spiParked && &armcpu_spi_park_to_boot) {
                    armcpu_spi_park_to_boot(0);
                    spiParked = false;
                }
            }
        }
        /* Track true display-on static idle separately from PSCI off idle so LTPO 60/30 Hz engages. */
        if (displayOn && !boost && !framing && !heavyFraming && frameIdle250ms && quietIdle && !videoActive) {
            displayStaticIdleNs += ns;
        } else {
            displayStaticIdleNs = 0;
        }
        /* Drive OLED static-idle autorefresh divider (120 -> 60 -> 30 Hz) + 60fps video lock. */
        if (&nuwa_panel_set_ar_div) {
            const uint32_t wantDiv = nuwa_pwr_ltpo_target_div(
                displayOn ? 1u : 0u, boost ? 1u : 0u, videoActive, quietIdle ? 1u : 0u,
                displayOn ? displayStaticIdleNs : psciStaticIdleNs);
            nuwa_panel_set_ar_div(wantDiv);
        }
        if (gMemBcm.ready) {
            reclaimMemBcmInFlight();
            memTier = gMemBcm.tier;
            if (wantTier > memTier) {
                memDownNs = 0;
                if (applyMemBcmTier(wantTier)) memTier = wantTier;
            } else if (wantTier < memTier) {
                memDownNs += ns;
                /* #62 Bug 2: wire dead nuwa_pwr_mem_down_hold_ns() (160/240/320 ms) replacing hardcoded 960 ms. */
                const uint64_t downHold = nuwa_pwr_mem_down_hold_ns(displayOn ? 1u : 0u, memTier, frameIdle250ms ? 1u : 0u);
                if (memDownNs >= downHold) {
                    if (applyMemBcmTier(wantTier)) { memTier = wantTier; memDownNs = 0; }
                }
            } else {
                memDownNs = 0;
                if (gMemBcm.inFlight) reclaimMemBcmInFlight();
            }
        }
        /* Accumulate monotonic power-profile residency counters. */
        {
            const uint32_t mt = (gMemBcm.tier < 3u) ? gMemBcm.tier : 2u;
            const uint32_t lt = (wantTier < 3u) ? wantTier : 2u;
            __atomic_fetch_add(&gPwrCpuTotalNs, ns, __ATOMIC_RELAXED);
            __atomic_fetch_add(&gPwrMemTierNs[mt], ns, __ATOMIC_RELAXED);
            __atomic_fetch_add(&gPwrL3TierNs[lt], ns, __ATOMIC_RELAXED);
            __atomic_store_n(&gPwrMemCurTier, mt, __ATOMIC_RELAXED);
            __atomic_store_n(&gPwrL3CurMhz, gL3.votedKHz / 1000u, __ATOMIC_RELAXED);
            for (unsigned d = 0; d < 3; ++d) {
                const uint32_t cnt = gLevels[d].count ? gLevels[d].count : 1u;
                const uint32_t b = (uint32_t)cur[d] * 4u / cnt;
                const unsigned band = (b < 4u) ? b : 3u;
                __atomic_fetch_add(&gPwrCpuBandNs[d][band], ns, __ATOMIC_RELAXED);
                __atomic_fetch_add(&gPwrCpuBusyNs[d], (uint64_t)busy[d] * ns / 1000ULL, __ATOMIC_RELAXED);
                __atomic_store_n(&gPwrCpuCurMhz[d], gSnapshot.domain[d].stateKHz / 1000u, __ATOMIC_RELAXED);
            }
        }
        if (native_cpufreq_rec *ring = native_cpufreq_ring) {
            const uint32_t n = __atomic_fetch_add(&native_cpufreq_count, 1u, __ATOMIC_RELAXED);
            ring[n & (kCpuFreqRing - 1)] = rec;
        }
        if (winNs >= 10000000000ull) {
            static unsigned loggedWindows = 0;
            for (unsigned d = 0; d < 3; ++d) {
                native_cpufreq_gov[d * 3] = changes[d];
                native_cpufreq_gov[d * 3 + 1] = (uint32_t)(khzNs[d] / winNs);
                native_cpufreq_gov[d * 3 + 2] = (uint32_t)(busyNs[d] / winNs);
                changes[d] = 0; khzNs[d] = busyNs[d] = 0;
                native_cpufreq_ramp[d * 3] = full[d];
                native_cpufreq_ramp[d * 3 + 1] = late[d];
                native_cpufreq_ramp[d * 3 + 2] = fullVote[d] ? (uint32_t)(fullState[d] * 100 / fullVote[d]) : 0;
                full[d] = late[d] = 0; fullVote[d] = fullState[d] = 0;
            }
            ++loggedWindows;
            if (gCpuFreqLog && (loggedWindows <= 12 || (loggedWindows <= 120 && loggedWindows % 6 == 0))) {
                printf("[nuwa-cpufreq] w%u d0=%uMHz(%u%%) d1=%uMHz(%u%%) d2=%uMHz(%u%%) L3=%uMHz memT=%u(s%u) boosts=%u disp=%u temp=%d/%d/%dC\n",
                       loggedWindows,
                       native_cpufreq_gov[1], native_cpufreq_gov[2],
                       native_cpufreq_gov[4], native_cpufreq_gov[5],
                       native_cpufreq_gov[7], native_cpufreq_gov[8],
                       gL3.votedKHz / 1000, gMemBcm.tier, gMemBcm.sends, native_cpufreq_boosts,
                       displayOn ? 1u : 0u,
                       native_thermal_now[0] == kThermalNone ? -1 : native_thermal_now[0] / 1000,
                       native_thermal_now[1] == kThermalNone ? -1 : native_thermal_now[1] / 1000,
                       native_thermal_now[2] == kThermalNone ? -1 : native_thermal_now[2] / 1000);
            }
            winNs = 0;
        }
    }
}
}

extern "C" void nuwa_cpufreq_pwr_snapshot(
    uint64_t *totalNs, uint64_t bandNs[3][4], uint64_t busyNs[3],
    uint64_t memTierNs[3], uint64_t l3TierNs[3], uint32_t curMhz[3],
    uint32_t *memTier, uint32_t *l3Mhz, uint32_t schedDiag[6]) {
    if (totalNs) *totalNs = __atomic_load_n(&gPwrCpuTotalNs, __ATOMIC_RELAXED);
    for (unsigned d = 0; d < 3; ++d) {
        if (bandNs) for (unsigned b = 0; b < 4; ++b) bandNs[d][b] = __atomic_load_n(&gPwrCpuBandNs[d][b], __ATOMIC_RELAXED);
        if (busyNs) busyNs[d] = __atomic_load_n(&gPwrCpuBusyNs[d], __ATOMIC_RELAXED);
        if (curMhz) curMhz[d] = __atomic_load_n(&gPwrCpuCurMhz[d], __ATOMIC_RELAXED);
    }
    if (memTierNs) for (unsigned t = 0; t < 3; ++t) memTierNs[t] = __atomic_load_n(&gPwrMemTierNs[t], __ATOMIC_RELAXED);
    if (l3TierNs) for (unsigned t = 0; t < 3; ++t) l3TierNs[t] = __atomic_load_n(&gPwrL3TierNs[t], __ATOMIC_RELAXED);
    if (memTier) *memTier = __atomic_load_n(&gPwrMemCurTier, __ATOMIC_RELAXED);
    if (l3Mhz) *l3Mhz = __atomic_load_n(&gPwrL3CurMhz, __ATOMIC_RELAXED);
    if (schedDiag) {
        for (unsigned i = 0; i < 6; ++i)
            schedDiag[i] = (&nuwa_sched_diag_sum)
                ? nuwa_sched_diag_sum(i)
                : ((&nuwa_sched_diag) ? __atomic_load_n(&nuwa_sched_diag[i], __ATOMIC_RELAXED) : 0u);
    }
}

extern "C" size_t sheng_cpufreq_snapshot_text(char *out, size_t capacity) {
    if (!out || !capacity) return 0;
    CpuSnapshot s = {};
    if (IOLock *lock = __atomic_load_n(&gSnapshotLock, __ATOMIC_ACQUIRE)) {
        IOLockLock(lock);
        s = gSnapshot;
        IOLockUnlock(lock);
    }
    uint64_t nowNs = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
    const uint64_t ageNs = s.sequence && nowNs >= s.sampleNs ? nowNs - s.sampleNs : 0;
    const uint32_t recMask = __atomic_load_n(&gAppliedRecMask, __ATOMIC_ACQUIRE);
    const uint32_t primePark = ((recMask & 0x80u) == 0u) ? 1u : 0u;
    const uint32_t goldMask = recMask | 0x80u;
    const uint32_t goldShed = (goldMask == SHENG_CPU_MASK_SHED_A710_2) ? 2u :
        ((goldMask == SHENG_CPU_MASK_SHED_A710_1) ? 1u : 0u);
    size_t n = (size_t)snprintf(out, capacity,
        "version=1 available=%u sequence=%llu sample_ns=%llu age_ns=%llu interval_ns=%llu mode=%u busy_valid=%u touch_boost=%u frame_floor=%u boost_enabled=%u gold_shed=%u prime_park=%u rec_mask=0x%x\n",
        s.sequence != 0, (unsigned long long)s.sequence, (unsigned long long)s.sampleNs,
        (unsigned long long)ageNs, (unsigned long long)s.intervalNs, s.mode, s.busyValid, s.flags & 1, (s.flags >> 1) & 1, gBoostEnabled ? 1u : 0u, goldShed, primePark, recMask);
    const char *const cpus[] = {"0-2", "3-6", "7"}, *const cores[] = {"A510/E", "A715+A710/M", "X3/P"};
    for (unsigned d = 0; d < 3 && n < capacity; ++d) {
        const DomainSnapshot &v = s.domain[d];
        n += (size_t)snprintf(out + n, capacity - n,
            "d%u cpus=%s cores=%s mapped=%u enabled=%u ready=%u state_khz=%u vote_khz=%u vote_valid=%u busy_pm=%u lut_min_khz=%u lut_max_khz=%u min_khz=%u max_khz=%u boost_khz=%u boost_active=%u\n",
            d, cpus[d], cores[d], v.mapped, v.enabled, v.ready, v.stateKHz, v.voteKHz, v.voteValid, v.busyPm,
            v.lutMinKHz, v.lutMaxKHz, v.minKHz, v.maxKHz, v.boostKHz, v.boostActive);
    }
    if (n < capacity) n += (size_t)snprintf(out + n, capacity - n,
        "l3 mapped=%u enabled=%u vote_khz=%u vote_valid=%u lut_min_khz=%u lut_max_khz=%u\n",
        s.l3.mapped, s.l3.enabled, s.l3.voteKHz, s.l3.voteValid, s.l3.lutMinKHz, s.l3.lutMaxKHz);
    if (n < capacity) n += (size_t)snprintf(out + n, capacity - n,
        "mem_bcm enabled=%u ready=%u tier=%u mc0_vote=%u sh0_vote=%u acv_vote=%u mc0_unit=%u sh0_unit=%u sends=%u\n",
        s.memBcm.enabled, s.memBcm.ready, s.memBcm.tier, s.memBcm.mc0Vote, s.memBcm.sh0Vote, s.memBcm.acvVote,
        s.memBcm.mc0Unit, s.memBcm.sh0Unit, s.memBcm.sends);
    if (n < capacity) n += (size_t)snprintf(out + n, capacity - n,
        "cpu_busy_pm=%u,%u,%u,%u,%u,%u,%u,%u\n",
        s.cpuBusyPm[0], s.cpuBusyPm[1], s.cpuBusyPm[2], s.cpuBusyPm[3],
        s.cpuBusyPm[4], s.cpuBusyPm[5], s.cpuBusyPm[6], s.cpuBusyPm[7]);
    return n < capacity ? n + 1 : capacity;
}

extern "C" size_t sheng_cpufreq_lut_snapshot_copy(void *out, size_t capacity) {
    if (!out || capacity < sizeof(sheng_cpufreq_lut_snapshot)) return 0;
    sheng_cpufreq_lut_snapshot snapshot = {};
    snapshot.version = SHENG_CPUFREQ_LUT_VERSION;
    snapshot.byte_size = sizeof(snapshot);
    snapshot.domain_count = SHENG_CPUFREQ_LUT_DOMAINS;
    snapshot.entries_per_domain = SHENG_CPUFREQ_LUT_ENTRIES;
    for (unsigned d = 0; d < SHENG_CPUFREQ_LUT_DOMAINS; ++d)
        snapshot.domain[d].duplicate_frequency_index = SHENG_CPUFREQ_LUT_NO_DUPLICATE_INDEX;
    if (IOLock *lock = __atomic_load_n(&gSnapshotLock, __ATOMIC_ACQUIRE)) {
        IOLockLock(lock);
        for (unsigned d = 0; d < SHENG_CPUFREQ_LUT_DOMAINS; ++d)
            snapshot.domain[d] = gRawLutSnapshot.domain[d];
        IOLockUnlock(lock);
    }
    memcpy(out, &snapshot, sizeof(snapshot));
    return sizeof(snapshot);
}

extern "C" void sheng_cpufreq_poll(void) {
    if (!gMode || !gLock) return;
    IOLockLock(gLock);
    for (unsigned d = 0; d < 3; ++d) {
        Window &w = gDomain[d];
        bool wanted = gMode == 3 || (gMode == 2 && d == 0);
        if (w.va && wanted && w.voted < 0 && (rd32(w.va, kRegEnable) & 1)) voteDomain(d);
    }
    if (gL3.va && gMode >= 3 && gL3.voted < 0 && (rd32(gL3.va, kRegEnable) & 1)) voteL3();
    refreshRow();
    if (gMode < 4 || !gSnapshot.sequence) {
        snapshotBegin(mach_absolute_time(), 0, nullptr, 0);
        for (unsigned d = 0; d < 3; ++d)
            snapshotDomain(d, gDomain[d].va && (rd32(gDomain[d].va, kRegEnable) & 1), false, 0);
        snapshotL3();
        snapshotMemBcm();
    }
    native_cpufreq_stage = 2;
    IOLockUnlock(gLock);
}

extern "C" void nuwa_cpufreq_display_power(bool on) {
    const bool wasOn = __atomic_exchange_n(&gDisplayPowered, on, __ATOMIC_ACQ_REL);
    __atomic_store_n(&nuwa_sched_panel_dark, on ? 0u : 1u, __ATOMIC_RELEASE);
    if (!on) {
        __atomic_store_n(&nuwa_sched_touch_boost_until_ns, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&nuwa_sched_compute_burst_until_ns, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&nuwa_wi_overrun_until_ns, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&gPowerkeyBoostUntilNs, 0ULL, __ATOMIC_RELEASE);
        __atomic_store_n(&nuwa_gpu_force_rail_until_ns, 0ULL, __ATOMIC_RELEASE);
    } else if (!wasOn) {
        nuwa_cpufreq_powerkey_boost();
        return;
    }
    __atomic_fetch_add(&gGovWakeSeq, 1u, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gGovWakeSeq);
}

extern "C" void nuwa_cpufreq_wake_wi(uint32_t sev) {
    const uint32_t bit = nuwa_cpufreq_wi_sev_bit(sev);
    if (bit == 0u) return;
    const uint32_t prevMask = __atomic_fetch_or(&gGovWiPendingMask, bit, __ATOMIC_RELEASE);
    __atomic_fetch_add(&gGovWiWakeSeq, 1u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&gGovWakeSeq, 1u, __ATOMIC_RELEASE);
    if (bit == NUWA_CPUFREQ_WAKE_BIT_OVERRUN ||
        nuwa_cpufreq_wi_highest_sev(bit) > nuwa_cpufreq_wi_highest_sev(prevMask)) {
        thread_wakeup((event_t)&gGovWakeSeq);
    }
}

extern "C" void nuwa_cpufreq_wake(void) {
    if (!__atomic_load_n(&gGovWantInputWake, __ATOMIC_ACQUIRE)) return;
    if (__atomic_exchange_n(&gGovWantInputWake, 0u, __ATOMIC_ACQ_REL)) {
        __atomic_fetch_add(&gGovWakeSeq, 1u, __ATOMIC_RELEASE);
        thread_wakeup((event_t)&gGovWakeSeq);
    }
}

struct CpussLlccMap {
    static constexpr unsigned kCap = 12u;
    uint64_t phys[kCap];
    uintptr_t va[kCap];
    IOMemoryMap *maps[kCap];
    unsigned count = 0u;
    uintptr_t lookup(uint64_t addr, bool forWrite) {
        const uint64_t pageMask = uint64_t(PAGE_SIZE) - 1u;
        const uint64_t page = addr & ~pageMask;
        const bool isBc = page >= NUWA_CPUSS_LLCC_BROADCAST && page < NUWA_CPUSS_LLCC_BROADCAST + 0x200000ull;
        const bool isBank = page >= NUWA_CPUSS_LLCC_BASE && page < NUWA_CPUSS_LLCC_BROADCAST;
        if (forWrite && !isBc) return 0u;
        if (!isBc && !isBank) return 0u;
        for (unsigned i = 0u; i < count; ++i) if (phys[i] == page) return va[i];
        if (count >= kCap) return 0u;
        IODeviceMemory *mem = IODeviceMemory::withRange(page, PAGE_SIZE);
        if (!mem) return 0u;
        const IOOptionBits opts = kIOMapAnywhere | kIOMapInhibitCache | (isBc ? 0u : kIOMapReadOnly);
        IOMemoryMap *m = mem->map(opts);
        mem->release();
        if (!m) return 0u;
        maps[count] = m;
        phys[count] = page;
        va[count] = static_cast<uintptr_t>(m->getVirtualAddress());
        return va[count++];
    }
    void releaseAll() {
        for (unsigned i = 0u; i < count; ++i) {
            if (maps[i]) { maps[i]->release(); maps[i] = nullptr; }
        }
        count = 0u;
    }
};
static int cpussLlccRd(void *c, uint64_t phys, uint32_t *out) {
    if (!c || !out || (phys & 3u)) return -1;
    const uintptr_t base = static_cast<CpussLlccMap *>(c)->lookup(phys, false);
    if (!base) return -1;
    *out = *reinterpret_cast<volatile uint32_t *>(base + (phys & (uint64_t(PAGE_SIZE) - 1u)));
    return 0;
}
static int cpussLlccWr(void *c, uint64_t phys, uint32_t val) {
    if (!c || (phys & 3u)) return -1;
    const uintptr_t base = static_cast<CpussLlccMap *>(c)->lookup(phys, true);
    if (!base) return -1;
    *reinterpret_cast<volatile uint32_t *>(base + (phys & (uint64_t(PAGE_SIZE) - 1u))) = val;
    return 0;
}
static void cpussLlccBar(void *) { __asm__ volatile("dsb sy" ::: "memory"); }
static void cpussLlccDelay(void *, unsigned us) { IODelay(us); }
static void runCpussLlcc() {
    unsigned llccMode = 0u;
    PE_parse_boot_argn("cpuss-llcc", &llccMode, sizeof(llccMode));
    CpussLlccMap map{};
    const NuwaCpussLlccIo io{&map, cpussLlccRd, cpussLlccWr, cpussLlccBar, cpussLlccDelay};
    NuwaCpussLlccStatus st{};
    nuwa_cpuss_llcc_run(&io, llccMode, &st);
    map.releaseAll();
    native_cpuss_llcc[0] = st.mode;
    native_cpuss_llcc[1] = st.version;
    native_cpuss_llcc[2] = st.banks_ok;
    native_cpuss_llcc[3] = st.act_status;
    native_cpuss_llcc[4] = st.attr0;
    native_cpuss_llcc[5] = st.attr1;
    native_cpuss_llcc[6] = st.bonus_ways;
    native_cpuss_llcc[7] = st.wrsc_en;
    native_cpuss_llcc[8] = st.already_active;
    native_cpuss_llcc[9] = st.activated;
    native_cpuss_llcc[10] = st.fail_code;
    printf("[nuwa-cpuss-llcc] mode=%u ver=0x%x banks=%u st=0x%x a1=0x%x bw=0x%x wr=0x%x already=%u act=%u fail=%u\n",
           st.mode, st.version, st.banks_ok, st.act_status, st.attr1,
           st.bonus_ways, st.wrsc_en, st.already_active, st.activated, st.fail_code);
}
extern "C" void sheng_cpufreq_probe(void) {
    unsigned mode = 0, capMHz = 0, minMHz = 0, eMinMHz = 768, boostMs = NUWA_CPUFREQ_TOUCH_BOOST_MS, frameMs = 100, framePct = 76, primeFramePct = 90, hidBoost = 1;
    unsigned boostEn = 0, boostMaxC = 78, boostResumeC = 0, memBcmEn = 1, thermalLegacy = 0, eShedEn = 1, goldShedEn = 1, d2ShedTurbo = 0;
    unsigned wiBoostEn = 1;
    PE_parse_boot_argn("nuwa-wi-boost", &wiBoostEn, sizeof(wiBoostEn));
    __atomic_store_n(&gNuwaWiBoostEn, wiBoostEn ? 1u : 0u, __ATOMIC_RELEASE);
    if (wiBoostEn) {
        sched_perfcontrol_register_callbacks(&gNuwaPerfctlCbs, 0);
        printf("[nuwa-cpufreq] registered perfcontrol WI/quantum callbacks (v7)\n");
    }
    PE_parse_boot_argn("cpufreq", &mode, sizeof(mode));
    PE_parse_boot_argn("cpufreq-cap", &capMHz, sizeof(capMHz));
    PE_parse_boot_argn("cpufreq-min", &minMHz, sizeof(minMHz));
    PE_parse_boot_argn("cpufreq-e-min", &eMinMHz, sizeof(eMinMHz));
    PE_parse_boot_argn("cpufreq-boost-ms", &boostMs, sizeof(boostMs));
    PE_parse_boot_argn("cpufreq-hid-boost", &hidBoost, sizeof(hidBoost));
    gHidBoost = (hidBoost != 0);
    unsigned d0HidBoost = 1;
    PE_parse_boot_argn("cpufreq-d0-hid-boost", &d0HidBoost, sizeof(d0HidBoost));
    gD0HidBoost = (d0HidBoost != 0);
    PE_parse_boot_argn("cpufreq-frame-ms", &frameMs, sizeof(frameMs));
    gBoostMs = boostMs;
    PE_parse_boot_argn("cpufreq-frame-pct", &framePct, sizeof(framePct));
    PE_parse_boot_argn("cpufreq-prime-frame-pct", &primeFramePct, sizeof(primeFramePct));
    gFrameMs = frameMs;
    gFramePct = framePct > 100 ? 100 : framePct;
    gPrimeFramePct = primeFramePct > 100 ? 100 : primeFramePct;
    gFloorKHz = minMHz * 1000;
    gEFloorKHz = eMinMHz * 1000;
    PE_parse_boot_argn("cpufreq-boost", &boostEn, sizeof(boostEn));
    PE_parse_boot_argn("cpufreq-boost-max-c", &boostMaxC, sizeof(boostMaxC));
    if (boostMaxC < 50) boostMaxC = 50;
    if (boostMaxC > 105) boostMaxC = 105;
    PE_parse_boot_argn("cpufreq-thermal-legacy", &thermalLegacy, sizeof(thermalLegacy));
    PE_parse_boot_argn("cpufreq-e-shed", &eShedEn, sizeof(eShedEn));
    PE_parse_boot_argn("edge-gold-lmh-shed", &goldShedEn, sizeof(goldShedEn));
    PE_parse_boot_argn("cpufreq-d2-shed-turbo", &d2ShedTurbo, sizeof(d2ShedTurbo));
    uint32_t d1LmhCapMHz = 0;
    const bool haveD1CapArg = PE_parse_boot_argn("cpufreq-d1-lmh-cap", &d1LmhCapMHz, sizeof(d1LmhCapMHz));
    gThermalLegacy = (thermalLegacy != 0);
    gEShedEnabled = (eShedEn != 0);
    gGoldShedMode = goldShedEn > 3u ? 3u : goldShedEn;
    gD2ShedTurbo = (d2ShedTurbo != 0);
    if (!haveD1CapArg) {
        gD1LmhCapKHz = 2323200u;
    } else if (d1LmhCapMHz == 0) {
        gD1LmhCapKHz = 0;
    } else {
        if (d1LmhCapMHz < 2188) d1LmhCapMHz = 2188;
        if (d1LmhCapMHz > 2803) d1LmhCapMHz = 2803;
        gD1LmhCapKHz = d1LmhCapMHz * 1000u + 999u;
    }
    gMemThermalActive = 0;
    boostResumeC = boostMaxC - (gThermalLegacy ? 7u : 3u);
    PE_parse_boot_argn("cpufreq-boost-resume-c", &boostResumeC, sizeof(boostResumeC));
    if (boostResumeC >= boostMaxC) boostResumeC = boostMaxC - 1;
    PE_parse_boot_argn("cpufreq-mem-bcm", &memBcmEn, sizeof(memBcmEn));
    unsigned cpufreqLog = 0;
    PE_parse_boot_argn("cpufreq-log", &cpufreqLog, sizeof(cpufreqLog));
    gCpuFreqLog = (cpufreqLog != 0);
    unsigned psciActiveWfi = 1;
    PE_parse_boot_argn("psci-active-wfi", &psciActiveWfi, sizeof(psciActiveWfi));
    gPsciActiveWfi = (psciActiveWfi != 0);
    gBoostEnabled = (boostEn != 0);
    gMemBcmEnabled = (memBcmEn != 0);
    gBoostMaxMc = (int32_t)boostMaxC * 1000;
    gBoostResumeMc = (int32_t)boostResumeC * 1000;
    for (unsigned d = 0; d < 3; ++d) gBoostThermalLatched[d] = false;
    if (!mode || gLock) return;
    gLock = IOLockAlloc();
    if (!gLock) return;
    __atomic_store_n(&gAppliedRecMask, SHENG_CPU_MASK_ALL, __ATOMIC_RELEASE);
    for (unsigned d = 0; d < SHENG_CPUFREQ_LUT_DOMAINS; ++d)
        gRawLutSnapshot.domain[d].duplicate_frequency_index = SHENG_CPUFREQ_LUT_NO_DUPLICATE_INDEX;
    native_cpufreq_stage = 1;
    gCapKHz = capMHz * 1000;
    for (unsigned d = 0; d < 3; ++d) mapWindow(gDomain[d], kDomainBase[d]);
    mapWindow(gL3, kL3Base);
    if (mode >= 4) initMemBcm();
    runCpussLlcc();
    gMode = mode;
    sheng_cpufreq_poll();
    printf("[nuwa-cpufreq] mode=%u boost=%u memBcm=%u(rdy=%u) | %s\n",
           gMode, gBoostEnabled ? 1u : 0u, gMemBcmEnabled ? 1u : 0u, gMemBcm.ready ? 1u : 0u, native_cpufreq_row);
    __atomic_store_n(&gSnapshotLock, gLock, __ATOMIC_RELEASE);
    if (mode >= 4) {
        thread_t thread = nullptr;
        if (kernel_thread_start(governorThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
    }
}

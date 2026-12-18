/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/task.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/libkern.h>
#include <mach/kmod.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>

#include "AdrenoPM4.h"

#include "ShengGmuCommandDb.h"
#include "ShengGmuCommandDbSource.h"
#include "ShengGmu.h"
#include "NuwaGmuVotesSource.h"
#include "NuwaGmuSource.h"
#include "NuwaGpuSmmuSource.h"
#include "NativeAdrenoFirmware.h"
#include "NativeAdrenoA740HwInit.h"
#include "NativeAdrenoABI.h"
#include "NativeAdrenoCpInit.h"
#include "NativeAdrenoGmuContext.h"
#include "NativeAdrenoGmuPlatform.h"
#include "NativeAdrenoGpuContext.h"
#include "NativeAdrenoKernelTime.h"
#include "NativeAdrenoPwrup.h"
#include "NativeAdrenoRing.h"
#include "NativeAdrenoSubmit.h"
#include "NativeAdrenoTimer.h"

extern "C" {
extern int get_preemption_level(void);
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t size);
extern char boot_progress_ext[8][48];
extern char boot_progress_ext_wide[2][112];
extern kmod_info_t g_kernel_kmod_info;
extern const uint8_t native_adreno_firmware_image[];
extern const uint64_t native_adreno_firmware_image_size;
extern const uint8_t native_adreno_sqe_firmware_image[];
extern const uint64_t native_adreno_sqe_firmware_image_size;
extern const uint8_t nuwa_adreno_zap_firmware_image[];
extern const uint64_t nuwa_adreno_zap_firmware_image_size;
extern volatile int native_gpu_addon_stage;
extern volatile int native_gpu_addon_status;
extern volatile int native_gpu_addon2_stage;
extern volatile int native_gpu_addon2_status;
extern volatile int native_gpu_addon_files;
extern volatile int native_gpu_addon_written;
extern volatile int native_gpu_addon_same;
extern volatile int native_gpu_addon_failed;
extern volatile int native_gpu_addon_error;
extern volatile uint32_t nuwa_dsp_cli, nuwa_dsp_vo, nuwa_dsp_vb;
extern uint32_t nuwa_sc_calls;
extern volatile uint32_t native_adreno_table_switches[8];
extern volatile uint32_t native_adreno_cp_aperture[4];
extern volatile uint32_t native_adreno_wc_enabled;
extern volatile uint32_t native_adreno_io_coherent __attribute__((weak_import));
extern volatile uint32_t native_adreno_owned_coherent __attribute__((weak_import));
char native_gpu_coherence_row[120] = "H unrun";
extern volatile uint32_t native_adreno_stall[24];
extern volatile uint32_t native_adreno_stall_mem[59];
extern volatile uint32_t native_touch_hid_reports;
extern volatile uint64_t nuwa_last_touch_ns;
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t nuwa_therm_gpu_max_lvl __attribute__((weak_import));
volatile uint32_t native_gpu_dcvs[15] = {};
void nuwa_cpufreq_install(void);
void nuwa_stage1_usb_dpu_probe(void);
bool native_adreno_fences(uint32_t *submitted, uint32_t *retired);
struct NuwaMetalDiagView {
	uint32_t opens, busy, bad, closes, reports, property_reads, foreign_opens, foreign_type, name_reads, calls, last_selector, last_status;
	uint32_t ext_entries, ext_selector, ext_status, ext_in, ext_out, tunnel_calls, probes, sel_bits[8], mb_maps, mb_calls, marks_total, marks[16], chk_macf, chk_res, chk_type, type_pass_lo, type_pass_hi, attach_status, inflight, inflight_since_calls, forced_unmaps;
	char opener[3][17];
	char reader[3][17];
	char name_reader[17];
	char starter[3][17];
	char report[64];
	char report2[64];
};
extern struct NuwaMetalDiagView native_adreno_metal_diag;
void nuwa_adreno_acc_static_init(void) __asm__("__GLOBAL__sub_I_NativeAdrenoAccelerator.cpp");
IOService *native_adreno_accelerator_allocate(void);
IOReturn native_adreno_publish(NativeAdrenoVm *vm, NativeAdrenoSubmit *submit, NativeAdrenoRing *ring,
    const NativeAdrenoRingClock *clock, const NativeAdrenoTimer *timer, const NativeAdrenoAbiDeviceInfo *info,
    uint32_t input_bits, uint32_t output_bits);
void nuwa_gpu_probe_install(void);
void nuwa_gpu_boot_diag_rows(char *r44, size_t n44, char *r45, size_t n45, char *r47, size_t n47);
}

namespace {

constexpr uint64_t kNuwaCmdDbPhys = NUWA_GMU_COMMAND_DB_BASE;
constexpr size_t kNuwaCmdDbBytes = SHENG_GMU_COMMAND_DB_BYTES; /* 0x20000 */

/* Verified mainline Linux SM8550 GCC & GPUCC offsets */
constexpr uint64_t kGccBase = 0x00100000ULL;
constexpr size_t kGccSize = 0x80000u;
constexpr uint32_t kGccGpuGpll0VoteReg = 0x52000u;
constexpr uint32_t kGccGpuGpll0Bit = 1u << 15;
constexpr uint32_t kGccGpuCfgAhbCbcr = 0x71004u;
constexpr uint32_t kGccGpuMemnocGfxCbcr = 0x71010u;
constexpr uint32_t kGccDdrssGpuAxiCbcr = 0x71154u;

constexpr uint64_t kGpuccBase = 0x03d90000ULL;
constexpr size_t kGpuccSize = 0xa000u;
constexpr uint32_t kGpuccHlos1VoteSmmuCbcr = 0x7000u;
constexpr uint32_t kGpuccCxoAonCbcr = 0x9004u;
constexpr uint32_t kGpuccDemetCbcr = 0x900cu;
constexpr uint32_t kGpuccCxGdscr = 0x9108u;
constexpr uint32_t kGpuccAhbCbcr = 0x911cu;
constexpr uint32_t kGpuccCxGmuCbcr = 0x913cu;
constexpr uint32_t kGpuccCxoCbcr = 0x9144u;
constexpr uint32_t kGpuccHubCxIntCbcr = 0x9148u;
constexpr uint32_t kGpuccGmuCmdRcgr = 0x9318u;
constexpr uint32_t kGpuccHubAonCbcr = 0x93e8u;
constexpr uint32_t kGpuccHubCmdRcgr = 0x93ecu;

/* KGSL-SMMU & GMU windows from NuwaGpuSmmuSource.h / NuwaGmuSource.h */
constexpr uint64_t kKgslSmmuBase = NUWA_GPU_SMMU_BASE;
constexpr size_t kKgslSmmuSize = NUWA_GPU_SMMU_BYTES;
constexpr uint64_t kGmuCoreBase = 0x03d6a000ULL;
constexpr size_t kGmuCoreSize = 0x35000u;
constexpr uint64_t kRsccBase = 0x03d50000ULL;
constexpr size_t kRsccSize = 0x10000u;
constexpr uint64_t kCxMiscBase = 0x03d9e000ULL;
constexpr size_t kCxMiscSize = 0x1000u;

/* Hardware-owned resources retained for the lifetime of the boot once Step 3 starts. */
static AdrenoHfiStartupConfig gStartupCfg;
static bool gStartupCfgReady = false;
static IODeviceMemory *gSmmuMem = nullptr;
static IOMemoryMap *gSmmuMap = nullptr;
static IODeviceMemory *gPayloadMem[5] = {};
static IOMemoryMap *gPayloadMap[5] = {};
static IODeviceMemory *gGmuWinMem[ShengGmuWindows] = {};
static IOMemoryMap *gGmuWinMap[ShengGmuWindows] = {};
static NativeAdrenoGmuPlatform gGmuPlat;
static ShengGmuDevice gGmuDev;
static IODeviceMemory *gGpuBufMem[4] = {};
static IOMemoryMap *gGpuBufMap[4] = {};
struct NuwaGpuWindow {
	volatile uint8_t *base;
	size_t bytes;
};
static NuwaGpuWindow gGpuWin = {};
extern "C" volatile uint8_t *nuwa_gpu_mmio_base = nullptr;
extern "C" size_t nuwa_gpu_mmio_bytes = 0u;
static NativeAdrenoRingIo gRingIo = {};
static NativeAdrenoRingCache gRingCache = {};
static NativeAdrenoRingClock gRingClock = {};
static NativeAdrenoRing gRing;
static NativeAdrenoCpInit gCpInit;
static NativeAdrenoSubmit gSubmit;
static NativeAdrenoTimer gTimer;
static NativeAdrenoTimeIo gTimerIo = {};
static NativeAdrenoAbiDeviceInfo gAbiInfo = {};
static volatile uint32_t gRingIdleEvent = 0;
static volatile int gZapStage = -1;
static volatile int64_t gZapSmcRes = 0;

struct ScmRes {
	int64_t a0;
	uint64_t a1;
};

static int ringIdle(void *) {
	if (ml_get_interrupts_enabled() && !ml_at_interrupt_context() && get_preemption_level() == 0) {
		assert_wait_timeout(event_t(&gRingIdleEvent), THREAD_UNINT, 50u, NSEC_PER_USEC);
		(void)thread_block(THREAD_CONTINUE_NULL);
	} else {
		IODelay(20);
	}
	return 0;
}

static ScmRes qcomScmSmc(uint64_t fnId, uint64_t argInfo, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3 = 0ULL) {
	uint64_t first = fnId;
	uint64_t a6 = 0;
	for (unsigned resume = 0, busy = 0; resume < 10000u;) {
		register uint64_t x0 __asm__("x0") = first;
		register uint64_t x1 __asm__("x1") = argInfo;
		register uint64_t x2 __asm__("x2") = a0;
		register uint64_t x3 __asm__("x3") = a1;
		register uint64_t x4 __asm__("x4") = a2;
		register uint64_t x5 __asm__("x5") = a3;
		register uint64_t x6 __asm__("x6") = a6;
		register uint64_t x7 __asm__("x7") = 0;
		__asm__ volatile("smc #0"
		                 : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
		                 :
		                 : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
		if (x0 == 1ULL) {
			first = 1ULL;
			a6 = x6;
			++resume;
			continue;
		}
		if (static_cast<int64_t>(x0) == -12 && busy++ < 20u) {
			first = fnId;
			a6 = 0;
			if (ml_get_interrupts_enabled() && !ml_at_interrupt_context() && get_preemption_level() == 0) {
				IOSleep(30);
			} else {
				IODelay(30000);
			}
			continue;
		}
		return ScmRes{static_cast<int64_t>(x0), x1};
	}
	return ScmRes{-1000, 0};
}

static void cleanDcacheRange(const void *addr, size_t bytes) {
	uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~uintptr_t(63);
	uintptr_t end = reinterpret_cast<uintptr_t>(addr) + bytes;
	for (; p < end; p += 64u) {
		__asm__ volatile("dc cvac, %0" :: "r"(p) : "memory");
	}
	__asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t readLe32(const uint8_t *p);
static inline uint32_t mmioRead32(volatile uint8_t *base, uint32_t off);
static inline void mmioWrite32(volatile uint8_t *base, uint32_t off, uint32_t v);

static constexpr uint32_t kGpuMhz[9] = {0u, 220u, 295u, 348u, 401u, 475u, 550u, 615u, 680u};
static constexpr unsigned kGpuTop = 8u;

static unsigned gpuLevelFor(uint32_t mhz) {
	for (unsigned l = 1u; l <= kGpuTop; ++l) {
		if (kGpuMhz[l] >= mhz) return l;
	}
	return kGpuTop;
}

static uint64_t gmuReadBusyCounter(volatile uint8_t *gmuBase) {
	constexpr uint32_t kHiOff = 0x1f845u * 4u - NUWA_GMU_CORE_GPU_DELTA;
	constexpr uint32_t kLoOff = 0x1f844u * 4u - NUWA_GMU_CORE_GPU_DELTA;
	for (unsigned i = 0; i < 4u; ++i) {
		const uint32_t h1 = mmioRead32(gmuBase, kHiOff);
		const uint32_t lo = mmioRead32(gmuBase, kLoOff);
		const uint32_t h2 = mmioRead32(gmuBase, kHiOff);
		if (h1 == h2) {
			return (uint64_t(h1) << 32) | lo;
		}
	}
	return 0ULL;
}

static void gpuDcvsThread(void *, wait_result_t) {
	volatile uint8_t *gmuBase = gGmuWinMap[ShengGmuCore]
	    ? reinterpret_cast<volatile uint8_t *>(gGmuWinMap[ShengGmuCore]->getVirtualAddress())
	    : nullptr;
	volatile uint8_t *gpuBase = __atomic_load_n(&gGpuWin.base, __ATOMIC_ACQUIRE);
	if (!gmuBase || !gpuBase) return;

	auto gmuWr = [&](uint32_t dw, uint32_t v) { mmioWrite32(gmuBase, dw * 4u - NUWA_GMU_CORE_GPU_DELTA, v); };
	auto gmuRd = [&](uint32_t dw) -> uint32_t { return mmioRead32(gmuBase, dw * 4u - NUWA_GMU_CORE_GPU_DELTA); };
	auto dcvsHfiWait = [](void *) -> int { IODelay(20); return 0; };

	/* Enable GMU XO power counter 0 (countable index 5 = GPU CX busy, 19.2 MHz). */
	gmuWr(0x23b0eu, 0xff000000u);
	const uint32_t sel0 = gmuRd(0x1f841u);
	gmuWr(0x1f841u, (sel0 & ~0xffu) | 5u);
	gmuWr(0x1f840u, 1u);

	// Wave B1 bright-screen idle floor: allow quiet desktop to drop to L1 (220 MHz)
	// while keeping instant bounce-back on touch (kGpuTop) or GPU wake (>=578 MHz).
	unsigned floor = 1u, boostMs = 1000u;
	(void)PE_parse_boot_argn("nuwa-gpu-dcvs-min", &floor, sizeof(floor));
	if (floor < 1u) floor = 1u;
	if (floor > kGpuTop) floor = kGpuTop;
	(void)PE_parse_boot_argn("nuwa-gpu-dcvs-boost-ms", &boostMs, sizeof(boostMs));

	unsigned cur = 1u, down = 0u, hold = 0u;
	bool idle = true;
	uint64_t lastBusy = gmuReadBusyCounter(gmuBase);
	uint64_t lastT = mach_absolute_time();
	uint64_t idleSince = lastT, wakeEnd = 0, touchEnd = 0, runNs = 0;
	uint64_t wakeAbs = 0, boostAbs = 0, idleDropAbs = 0;
	nanoseconds_to_absolutetime(50000000ULL, &wakeAbs);
	nanoseconds_to_absolutetime(uint64_t(boostMs) * 1000000ULL, &boostAbs);
	nanoseconds_to_absolutetime(280000000ULL, &idleDropAbs);
	uint32_t prevTouch = __atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED);
	uint32_t prevMetalCalls = native_adreno_metal_diag.calls;
	uint8_t metalHist = 0u;

	auto voteLevel = [&](unsigned lvl) {
		unsigned bw = 1u;
		(void)ShengGmuPerfVote(lvl, &bw);
		uint32_t gxVote[3] = {1u, lvl, bw};
		uint32_t ackBuf[16] = {};
		size_t ackWords = 0;
		uint32_t fwErr = 0;
		const AdrenoHfiStatus st = AdrenoHfiExchange(&gGmuDev.hfi, 30u, gxVote, 3u, 500u,
		                                             dcvsHfiWait, ackBuf, 16u, &ackWords, &fwErr);
		if (st == AdrenoHfiSuccess) {
			cur = lvl;
			native_gpu_dcvs[1] = cur;
			native_gpu_dcvs[2] = native_gpu_dcvs[2] + 1u;
		} else {
			native_gpu_dcvs[3] = native_gpu_dcvs[3] + 1u;
		}
	};

	native_gpu_dcvs[0] = 1u;
	voteLevel(floor);

	bool quietAtFloor = false;
	for (;;) {
		IOSleep(quietAtFloor ? 40u : 8u);
		const uint64_t t = mach_absolute_time();
		uint64_t ns = 0;
		absolutetime_to_nanoseconds(t - lastT, &ns);
		lastT = t;
		if (ns < 1000000ULL) continue;

		const uint64_t busy = gmuReadBusyCounter(gmuBase);
		const uint64_t dTicks = (busy >= lastBusy) ? (busy - lastBusy) : 0ULL;
		lastBusy = busy;
		uint64_t busyNs = (dTicks * 625ULL) / 12ULL; /* 19.2 MHz -> ns */
		if (busyNs > ns) busyNs = ns;

		const uint32_t rptr = mmioRead32(gpuBase, A740_CP_RB_RPTR * 4u);
		const uint32_t wptr = mmioRead32(gpuBase, A740_CP_RB_WPTR * 4u);
		const bool active = (busyNs > 0ULL) || (rptr != wptr);
		native_gpu_dcvs[4] = static_cast<uint32_t>((busyNs * 100ULL) / ns);

		const uint32_t dispFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
		const uint32_t curTouch = __atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED);
		if (curTouch != prevTouch) {
			prevTouch = curTouch;
			if (dispFlips > 3u && boostAbs) {
				touchEnd = t + boostAbs;
				native_gpu_dcvs[13] = native_gpu_dcvs[13] + 1u;
			}
		}
		uint64_t nowNs = 0;
		absolutetime_to_nanoseconds(t, &nowNs);
		const uint64_t lastTouchNs = __atomic_load_n(&nuwa_last_touch_ns, __ATOMIC_RELAXED);
		const bool touchActive = (dispFlips > 3u) && (boostMs > 0u) &&
		                         ((touchEnd && t < touchEnd) ||
		                          (lastTouchNs && nowNs >= lastTouchNs &&
		                           (nowNs - lastTouchNs) <= uint64_t(boostMs) * 1000000ULL));

		const uint32_t curMetalCalls = native_adreno_metal_diag.calls;
		metalHist = static_cast<uint8_t>(((metalHist << 1) | (curMetalCalls != prevMetalCalls ? 1u : 0u)) & 0x0fu);
		prevMetalCalls = curMetalCalls;
		uint32_t metalPop = 0u;
		for (uint32_t b = 0; b < 4u; ++b) metalPop += (metalHist >> b) & 1u;
		const bool metalActive = (dispFlips > 3u) && (metalPop >= 2u);

		if (active && idle) {
			idle = false;
			wakeEnd = t + wakeAbs;
			native_gpu_dcvs[14] = native_gpu_dcvs[14] + 1u;
		} else if (!active && !idle) {
			idle = true;
			idleSince = t;
		}

		runNs = (busyNs * 100ULL >= ns * 95ULL) ? (runNs + ns) : 0ULL;
		const uint32_t needMhz = static_cast<uint32_t>((busyNs * uint64_t(kGpuMhz[cur]) * 2ULL) / ns);
		unsigned want = cur;

		if (busyNs * 100ULL > ns * 85ULL || runNs >= 50000000ULL) {
			want = kGpuTop;
			down = 0u;
			hold = 1u;
		} else {
			const unsigned upLvl = gpuLevelFor((needMhz * 11u) / 10u);
			if (upLvl > cur) {
				want = upLvl;
				down = 0u;
				hold = 1u;
			} else if (active && cur > floor && (needMhz * 10u) <= (kGpuMhz[cur - 1u] * 8u)) {
				if (++down >= 4u + hold) {
					want = cur - 1u;
					down = 0u;
					hold = 0u;
				}
			} else if (!active && cur > floor && (t - idleSince) >= idleDropAbs) {
				/* Smooth step-down (1 OPP per idleDropAbs) instead of cliff-dropping to L3. */
				want = cur - 1u;
				idleSince = t;
				down = 0u;
				hold = 0u;
			} else {
				down = 0u;
			}
		}

		if (wakeEnd && t < wakeEnd) {
			const uint32_t wMhz = (kGpuMhz[cur] * 2u > 578u) ? (kGpuMhz[cur] * 2u) : 578u;
			const unsigned wLvl = gpuLevelFor(wMhz);
			if (want < wLvl) want = wLvl;
		}
		if (metalActive) {
			const unsigned mLvl = (kGpuTop >= 6u) ? 6u : kGpuTop;
			if (want < mLvl) want = mLvl;
		}
		if (touchActive) {
			want = kGpuTop;
		}
		quietAtFloor = !active && !touchActive && (want <= floor) &&
		               ((t - idleSince) >= idleDropAbs);
		if (&nuwa_therm_gpu_max_lvl != nullptr) {
			const unsigned capLvl = __atomic_load_n(&nuwa_therm_gpu_max_lvl, __ATOMIC_RELAXED);
			if (capLvl >= 1u && want > capLvl) want = capLvl;
		}
		if (want < floor) want = floor;
		if (want != cur) {
			voteLevel(want);
		}
	}
}

static void startGpuDcvs() {
	unsigned en = 1u;
	(void)PE_parse_boot_argn("nuwa-gpu-dcvs", &en, sizeof(en));
	if (!en) return;
	thread_t th = nullptr;
	if (kernel_thread_start(gpuDcvsThread, nullptr, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	}
}

static bool loadZapShaderAndUnsecure() {
	/* nuwa /reserved-memory/gpu-micro-code-region@9b09a000 (0x2000), GPU_PAS_ID = 13.
	 * a740_zap.mbn PH[1] PT_LOAD: paddr=0x1000, filesz=memsz=0x430 -> hi - lo = 0x1000. */
	constexpr uint64_t kZapRegionPhys = 0x9b09a000ULL;
	constexpr size_t kZapRegionSize = 0x2000u;
	constexpr size_t kZapMemSetupSize = 0x1000u;
	constexpr uint64_t kGpuPasId = 13ULL;
	constexpr size_t kSeg0Size = 0x94u;
	constexpr size_t kSeg1Off = 0x1000u;
	constexpr size_t kSeg1Size = 0x430u;
	constexpr size_t kSeg2Off = 0x2000u;
	constexpr size_t kSeg2Size = 0xf38u;

	gZapStage = 1;
	if (nuwa_adreno_zap_firmware_image_size != 12088ULL) {
		return false;
	}

	/* 1. Build 4 KiB physically contiguous metadata buffer (seg0 + seg2) for PAS_INIT_IMAGE. */
	IOBufferMemoryDescriptor *metaBuf = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(
	    kernel_task, kIODirectionInOut | kIOMemoryPhysicallyContiguous, 4096u, 0xfffffff000ULL);
	if (!metaBuf) {
		gZapStage = 2;
		return false;
	}
	uint8_t *metaPtr = static_cast<uint8_t *>(metaBuf->getBytesNoCopy());
	IOByteCount metaSegLen = 0;
	const addr64_t metaPhys = metaBuf->getPhysicalSegment(0, &metaSegLen, kIOMemoryMapperNone);
	if (!metaPtr || !metaPhys || metaSegLen < 4096u) {
		metaBuf->release();
		gZapStage = 3;
		return false;
	}
	memset(metaPtr, 0, 4096u);
	memcpy(metaPtr, nuwa_adreno_zap_firmware_image, kSeg0Size);
	memcpy(metaPtr + kSeg0Size, nuwa_adreno_zap_firmware_image + kSeg2Off, kSeg2Size);
	cleanDcacheRange(metaPtr, 4096u);

	/* 2. TZ SCM PAS_INIT_IMAGE (metadata) -> PAS_MEM_SETUP (before staging segment). */
	gZapStage = 5;
	ScmRes r = qcomScmSmc(0x42000201ULL, 0x82ULL, kGpuPasId, metaPhys, 0ULL);
	metaBuf->release();
	gZapSmcRes = r.a0 ? r.a0 : static_cast<int64_t>(r.a1);
	if (r.a0 || r.a1) {
		return false;
	}

	gZapStage = 6;
	r = qcomScmSmc(0x42000202ULL, 0x03ULL, kGpuPasId, kZapRegionPhys, kZapMemSetupSize);
	gZapSmcRes = r.a0 ? r.a0 : static_cast<int64_t>(r.a1);
	if (r.a0 || r.a1) {
		return false;
	}

	/* 3. Stage PT_LOAD (seg1, 0x430 bytes) into reserved 0x9b09a000 via NC mapping, then unmap. */
	gZapStage = 4;
	IODeviceMemory *zapMem = IODeviceMemory::withRange(kZapRegionPhys, kZapRegionSize);
	IOMemoryMap *zapMap = zapMem ? zapMem->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
	if (!zapMap || !zapMap->getVirtualAddress() || zapMap->getLength() < kZapRegionSize) {
		if (zapMap) zapMap->release();
		if (zapMem) zapMem->release();
		return false;
	}
	volatile uint32_t *zapDst = reinterpret_cast<volatile uint32_t *>(zapMap->getVirtualAddress());
	for (size_t i = 0; i < kZapMemSetupSize / 4u; ++i) {
		zapDst[i] = 0u;
	}
	for (size_t off = 0; off < kSeg1Size; off += 4u) {
		zapDst[off / 4u] = readLe32(nuwa_adreno_zap_firmware_image + kSeg1Off + off);
	}
	__asm__ volatile("dsb sy" ::: "memory");
	zapMap->release();
	zapMem->release();

	/* 4. TZ SCM PAS_AUTH_AND_RESET. */
	gZapStage = 7;
	r = qcomScmSmc(0x42000205ULL, 0x01ULL, kGpuPasId, 0ULL, 0ULL);
	gZapSmcRes = r.a0 ? r.a0 : static_cast<int64_t>(r.a1);
	if (r.a0 || r.a1) {
		return false;
	}

	/* 5. Submit CP_SET_SECURE_MODE (0x66) = 0 to drop GPU out of secure mode! */
	gZapStage = 8;
	uint32_t pkt[2] = {0u, 0u};
	if (AdrenoPM4Type7(0x66u, 1u, &pkt[0]) != AdrenoPM4Success) {
		return false;
	}
	uint32_t zapFence = 0;
	if (gRing.submit(pkt, 2u, &zapFence) != kIOReturnSuccess) {
		gZapStage = 9;
		return false;
	}
	if (gRing.wait(zapFence, &gRingClock, 500000u, nullptr) != NativeAdrenoRingFenceComplete) {
		gZapStage = 10;
		return false;
	}
	gZapStage = 0;
	gZapSmcRes = 0;
	return true;
}

static bool nuwaDramReadPage(uint64_t pa, uint32_t *out) {
	const vm_offset_t page = ml_io_map_unmappable(static_cast<vm_offset_t>(pa), 0x1000u, 0x7u /* VM_WIMG_IO */);
	if (!page) return false;
	for (unsigned i = 0; i < 1024u; ++i) {
		out[i] = reinterpret_cast<const volatile uint32_t *>(page)[i];
	}
	ml_io_unmap(page, 0x1000u);
	return true;
}

static bool nuwaGpuCopyPage(uint64_t src, uint64_t dst) {
	uint32_t words[8] = {};
	if (AdrenoPM4Type7(0x75u, 5u, &words[0]) != AdrenoPM4Success ||
	    AdrenoPM4Type7(0x12u, 0u, &words[6]) != AdrenoPM4Success) {
		return false;
	}
	words[1] = 1024u;
	words[2] = static_cast<uint32_t>(src);
	words[3] = static_cast<uint32_t>(src >> 32);
	words[4] = static_cast<uint32_t>(dst);
	words[5] = static_cast<uint32_t>(dst >> 32);
	uint32_t fence = 0u;
	if (gRing.submit(words, 7u, &fence) != kIOReturnSuccess) return false;
	return gRing.wait(fence, &gRingClock, 500000u, nullptr) == NativeAdrenoRingFenceComplete;
}

// Port of arm64e-fuxi GpuPowerProbe.cpp:1142-1211: prove SM8550 GPU hardware IO-coherence
// in both CPU->GPU and GPU->CPU directions before enabling native_adreno_io_coherent / owned_coherent.
static void runGpuCoherenceProbe(NativeAdrenoVm *vm) {
	unsigned wanted = 1u;
	PE_parse_boot_argn("sheng-gpu-coherent", &wanted, sizeof(wanted));
	if (!wanted || !vm || !&native_adreno_io_coherent) {
		snprintf(native_gpu_coherence_row, sizeof(native_gpu_coherence_row),
		         "H skip (arg %u vm %d)", wanted, vm != nullptr ? 1 : 0);
		return;
	}
	constexpr uint64_t kIova = 0x18000000ULL;
	constexpr size_t kBytes = 4u * 4096u;
	uint8_t *buf = static_cast<uint8_t *>(IOMallocAligned(kBytes, 4096u));
	NativeAdrenoMemory mem;
	uint64_t handle = 0u;
	uint32_t k[8] = {};
	unsigned attempts = 0u;
	IOReturn st = buf ? mem.importTask(kernel_task, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(buf)),
	                                   kBytes, 40u, kBytes)
	                  : kIOReturnNoMemory;
	k[0] = 1u;
	if (!st) { k[0] = 2u; st = vm->map(&mem, 0u, kIova, 3u, 1u, 3u, &handle); }
	uint64_t phys[4] = {};
	for (size_t j = 0; !st && j < mem.spanCount(); ++j) {
		for (size_t at = 0; at < mem.spans()[j].bytes; at += 4096u) {
			const size_t pg = (mem.spans()[j].offset + at) / 4096u;
			if (pg < 4u) phys[pg] = mem.spans()[j].physical + at;
		}
	}
	static uint32_t words[1024];
	bool pass = false;
	if (!st && phys[0] && phys[1] && phys[2] && phys[3]) {
		k[0] = 3u;
		volatile uint32_t *S = reinterpret_cast<volatile uint32_t *>(buf);
		volatile uint32_t *D = S + 1024u;
		volatile uint32_t *R = S + 2048u;
		volatile uint32_t *T = S + 3072u;
		bool dirty = false;
		for (unsigned attempt = 0; attempt < 8u && !st && !dirty; ++attempt) {
			attempts = attempt + 1u;
			for (unsigned i = 0; i < 1024u; ++i) {
				S[i] = 0x11110000u | i;
				D[i] = 0u;
				R[i] = 0x33330000u | i;
				T[i] = 0x44440000u | i;
			}
			st = NativeAdrenoMaintainOwnedPages(buf, kBytes, NativeAdrenoCleanInvalidate);
			for (unsigned i = 0; i < 1024u; ++i) S[i] = 0x22220000u | i;
			__asm__ volatile("dsb sy" ::: "memory");
			k[1] = 0u;
			if (!st && nuwaDramReadPage(phys[0], words)) {
				for (unsigned i = 0; i < 1024u; i += 16u) k[1] += (words[i] == (0x11110000u | i)) ? 1u : 0u;
			}
			dirty = (k[1] >= 48u);
		}
		if (!st && dirty) {
			k[0] = 4u;
			if (nuwaGpuCopyPage(kIova, kIova + 4096u) && nuwaDramReadPage(phys[1], words)) {
				k[0] = 5u;
				for (unsigned i = 0; i < 1024u; ++i) {
					k[2] += (words[i] == (0x22220000u | i)) ? 1u : 0u;
					k[3] += (words[i] == (0x11110000u | i)) ? 1u : 0u;
				}
			}
		}
		if (!st && k[0] == 5u) st = NativeAdrenoMaintainOwnedPages(const_cast<uint32_t *>(T), 4096u, NativeAdrenoClean);
		uint32_t touch = 0u;
		for (unsigned i = 0; i < 1024u; ++i) touch += T[i];
		__asm__ volatile("dsb sy" ::: "memory");
		if (!st && k[0] == 5u && nuwaGpuCopyPage(kIova + 8192u, kIova + 12288u)) {
			k[0] = 6u;
			for (unsigned i = 0; i < 1024u; ++i) k[4] += (T[i] == (0x33330000u | i)) ? 1u : 0u;
			if (nuwaDramReadPage(phys[3], words)) {
				for (unsigned i = 0; i < 1024u; ++i) k[5] += (words[i] == (0x33330000u | i)) ? 1u : 0u;
			}
		}
		(void)touch;
		pass = (k[0] == 6u && k[1] >= 48u && k[2] == 1024u && k[4] == 1024u && k[5] == 1024u);
	}
	k[6] = static_cast<uint32_t>(st);
	if (handle) (void)vm->unmap(handle);
	if (buf) (void)NativeAdrenoMaintainOwnedPages(buf, kBytes, NativeAdrenoCleanInvalidate);
	(void)mem.release();
	if (buf) IOFreeAligned(buf, kBytes);
	native_adreno_io_coherent = pass ? 1u : 0u;
	if (&native_adreno_owned_coherent) {
		unsigned ownedCoh = 1u;
		PE_parse_boot_argn("sheng-gpu-owned-coherent", &ownedCoh, sizeof(ownedCoh));
		native_adreno_owned_coherent = (pass && ownedCoh) ? 1u : 0u;
	}
	snprintf(native_gpu_coherence_row, sizeof(native_gpu_coherence_row),
	         "H d%u/64 a%u r%u/%u w%u/%u s%x k%u -> %s(oc=%u)",
	         k[1], attempts, k[2], k[3], k[4], k[5], k[6], k[0],
	         pass ? "on" : "off",
	         (&native_adreno_owned_coherent && native_adreno_owned_coherent) ? 1u : 0u);
}

static inline uint32_t mmioRead32(volatile uint8_t *base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void mmioWrite32(volatile uint8_t *base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
}

static uint32_t readLe32(const uint8_t *p) {
	return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
	       (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static uint16_t readLe16(const uint8_t *p) {
	return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

static void auxMaxLevel(const ShengGmuAux &aux, uint16_t *outMax) {
	uint16_t hi = 0;
	for (size_t off = 0; off + 2 <= aux.bytes; off += 2) {
		uint16_t v = readLe16(aux.data + off);
		if (v > hi) {
			hi = v;
		}
	}
	*outMax = hi;
}

static void publishExt(unsigned slot, const char *msg) {
	if (slot >= 8u) {
		return;
	}
	size_t n = strlen(msg);
	if (n > 47u) {
		n = 47u;
	}
	memcpy(boot_progress_ext[slot], msg, n);
	boot_progress_ext[slot][n] = '\0';
}

static void publishWide(unsigned slot, const char *msg) {
	if (slot >= 2u) {
		return;
	}
	size_t n = strlen(msg);
	if (n > 111u) {
		n = 111u;
	}
	memcpy(boot_progress_ext_wide[slot], msg, n);
	boot_progress_ext_wide[slot][n] = '\0';
}

static bool enableCbcr(volatile uint8_t *base, uint32_t off, uint32_t *outVal) {
	uint32_t v = mmioRead32(base, off);
	if ((v & 1u) == 0u) {
		mmioWrite32(base, off, v | 1u);
	}
	v = mmioRead32(base, off);
	if ((v & (1u << 1)) != 0u) {
		/* Hardware clock gating (HW_CTL, bit 1): CLK_OFF stays 1 while bus is idle. */
		IODelay(20);
		if (outVal) *outVal = mmioRead32(base, off);
		return true;
	}
	for (unsigned i = 0; i < 500u; ++i) {
		v = mmioRead32(base, off);
		if ((v & (1u << 31)) == 0u) {
			if (outVal) *outVal = v;
			return true;
		}
		IODelay(10);
	}
	if (outVal) *outVal = v;
	return false;
}

static bool configureRcg2(volatile uint8_t *base, uint32_t cmdOff, uint32_t srcSel, uint32_t hidDiv) {
	const uint32_t cfg = ((srcSel & 7u) << 8) | (hidDiv & 0x1fu);
	mmioWrite32(base, cmdOff + 4u, cfg);
	uint32_t cmd = mmioRead32(base, cmdOff);
	mmioWrite32(base, cmdOff, cmd | 1u);
	for (unsigned i = 0; i < 500u; ++i) {
		if ((mmioRead32(base, cmdOff) & 1u) == 0u) {
			return true;
		}
		IODelay(10);
	}
	return false;
}

static bool enableGdsc(volatile uint8_t *base, uint32_t off, uint32_t *outVal) {
	uint32_t v = mmioRead32(base, off);
	if ((v & 1u) != 0u) {
		mmioWrite32(base, off, v & ~1u);
	}
	for (unsigned i = 0; i < 1000u; ++i) {
		v = mmioRead32(base, off);
		if ((v & (1u << 31)) != 0u) {
			if (outVal) *outVal = v;
			return true;
		}
		IODelay(10);
	}
	if (outVal) *outVal = v;
	return false;
}

static void probeCommandDb() {
	IODeviceMemory *mem = IODeviceMemory::withRange(kNuwaCmdDbPhys, kNuwaCmdDbBytes);
	if (!mem) {
		publishExt(4, "cmd-db: IODeviceMemory failed");
		return;
	}
	IOMemoryMap *map = mem->map(kIOMapInhibitCache | kIOMapReadOnly);
	if (!map || !map->getVirtualAddress() || map->getLength() < kNuwaCmdDbBytes) {
		if (map) map->release();
		mem->release();
		publishExt(4, "cmd-db: map failed");
		return;
	}

	uint8_t *snap = static_cast<uint8_t *>(IOMalloc(kNuwaCmdDbBytes));
	if (!snap) {
		map->release();
		mem->release();
		publishExt(4, "cmd-db: IOMalloc failed");
		return;
	}

	const volatile uint8_t *src = reinterpret_cast<const volatile uint8_t *>(map->getVirtualAddress());
	for (size_t i = 0; i < kNuwaCmdDbBytes; ++i) {
		snap[i] = src[i];
	}
	map->release();
	mem->release();

	const uint32_t ver = readLe32(snap + 0);
	const uint32_t magic = readLe32(snap + 4);

	ShengGmuVoteInputs inputs;
	memset(&inputs, 0, sizeof(inputs));
	inputs.chip_id = NUWA_GMU_VOTES_CHIP_ID;
	inputs.enable_acd = 0;
	inputs.enable_ifpc = 0;

	const ShengGmuDbStatus dbSt = ShengGmuCommandDbInputs(
	    snap, kNuwaCmdDbBytes, NUWA_GMU_COMMAND_DB_EXPECTED_VERSION, &inputs);
	memset(&gStartupCfg, 0, sizeof(gStartupCfg));
	gStartupCfgReady = false;
	int voteSt = -1;
	if (dbSt == ShengGmuDbSuccess) {
		voteSt = static_cast<int>(ShengGmuBuildStartup(&inputs, &gStartupCfg));
		if (voteSt == static_cast<int>(AdrenoHfiStartupSuccess)) {
			gStartupCfgReady = true;
		}
	}

	char row3[48];
	snprintf(row3, sizeof(row3), "cmdb v=%x m=%x db=%d vs=%d gx=%u",
	         ver, magic, static_cast<int>(dbSt), voteSt, inputs.gmxc_present);
	publishExt(4, row3);

	if (dbSt == ShengGmuDbSuccess) {
		uint16_t gfxHi = 0, mxHi = 0, cxHi = 0, gxHi = 0;
		auxMaxLevel(inputs.gfx, &gfxHi);
		auxMaxLevel(inputs.mx, &mxHi);
		auxMaxLevel(inputs.cx, &cxHi);
		if (inputs.gmxc_present) {
			auxMaxLevel(inputs.gmxc, &gxHi);
		}
		char row4[48];
		snprintf(row4, sizeof(row4), "lvl g=%zu/%x m=%zu/%x c=%zu/%x x=%zu/%x",
		         inputs.gfx.bytes, gfxHi, inputs.mx.bytes, mxHi,
		         inputs.cx.bytes, cxHi, inputs.gmxc.bytes, gxHi);
		publishExt(5, row4);

		char wide0[112];
		snprintf(wide0, sizeof(wide0),
		         "bcm SH0=%x(%zu) MC0=%x(%zu) ACV=%x(%zu) CN0=%x opp=%u/%u bw=%u",
		         inputs.sh0.address, inputs.sh0.aux.bytes,
		         inputs.mc0.address, inputs.mc0.aux.bytes,
		         inputs.acv.address, inputs.acv.aux.bytes,
		         inputs.cn0_address, gStartupCfg.gpu_count,
		         gStartupCfg.gmu_count, gStartupCfg.bandwidth_count);
		publishWide(0, wide0);
		IOLog("nuwa-gpu-probe: %s | %s | %s\n", row3, row4, wide0);
	} else {
		IOLog("nuwa-gpu-probe: %s\n", row3);
	}

	IOFree(snap, kNuwaCmdDbBytes);
}

static void bringupGmuAndGpu(volatile uint8_t *smmu, bool gmuClkOk, uint32_t mode) {
	if (!gStartupCfgReady || !gmuClkOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "step3 prereq cfg=%u gmuclk=%u",
		         gStartupCfgReady ? 1u : 0u, gmuClkOk ? 1u : 0u);
		publishExt(6, msg);
		return;
	}

	/* 1. Build GMU SMMU context: bank=1, asid=1, SMR slot=1, SID=5. */
	NativeAdrenoGmuContextReport gmuCtxRep;
	memset(&gmuCtxRep, 0, sizeof(gmuCtxRep));
	IOReturn st = NativeAdrenoGmuContextBringup(
	    smmu, kKgslSmmuSize, 1u, 1u, 1u, NUWA_GPU_SMMU_GMU_SID, nullptr, &gmuCtxRep);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuC fail st=%x s=%u p=%u/%u r=%u",
		         static_cast<unsigned>(st), gmuCtxRep.step,
		         gmuCtxRep.program_phase, gmuCtxRep.program_status, gmuCtxRep.route_status);
		publishExt(6, msg);
		IOLog("nuwa-gpu-step3: %s mm=%x\n", msg, gmuCtxRep.mismatch);
		return;
	}

	/* 2. Map GMU payloads as Normal non-cacheable (matching GMU MAIR index 0) and retain forever. */
	NativeAdrenoGmuPayload payloads[5];
	memset(payloads, 0, sizeof(payloads));
	st = NativeAdrenoGmuContextPayloads(payloads);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuPay fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}
	for (unsigned i = 0; i < 5u; ++i) {
		gPayloadMem[i] = IODeviceMemory::withRange(payloads[i].physical, payloads[i].bytes);
		gPayloadMap[i] = gPayloadMem[i] ? gPayloadMem[i]->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (!gPayloadMap[i] || !gPayloadMap[i]->getVirtualAddress() ||
		    gPayloadMap[i]->getLength() < payloads[i].bytes) {
			char msg[48];
			snprintf(msg, sizeof(msg), "gmuPay map%u fail", i);
			publishExt(6, msg);
			return;
		}
	}

	/* 3. Map the 5 GMU MMIO windows and retain forever. */
	NativeAdrenoGmuWindow gmuWins[ShengGmuWindows];
	memset(gmuWins, 0, sizeof(gmuWins));
	for (unsigned i = 0; i < ShengGmuWindows; ++i) {
		gGmuWinMem[i] = IODeviceMemory::withRange(nuwa_gmu_window_physical[i], nuwa_gmu_window_bytes[i]);
		gGmuWinMap[i] = gGmuWinMem[i] ? gGmuWinMem[i]->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
		if (!gGmuWinMap[i] || !gGmuWinMap[i]->getVirtualAddress() ||
		    gGmuWinMap[i]->getLength() < nuwa_gmu_window_bytes[i]) {
			char msg[48];
			snprintf(msg, sizeof(msg), "gmuWin map%u fail", i);
			publishExt(6, msg);
			return;
		}
		gmuWins[i].base = reinterpret_cast<volatile uint8_t *>(gGmuWinMap[i]->getVirtualAddress());
		gmuWins[i].bytes = nuwa_gmu_window_bytes[i];
	}

	memset(&gGmuDev, 0, sizeof(gGmuDev));
	st = gGmuPlat.bind(gmuWins, &gGmuDev.io);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuBind fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}
	NativeAdrenoGmuTime gmuTime{nullptr, NativeAdrenoKernelTime::now_us, NativeAdrenoKernelTime::wait_us};
	st = NativeAdrenoGmuPlatform::services(&gmuTime, &gGmuDev.services);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuSvc fail st=%x", static_cast<unsigned>(st));
		publishExt(6, msg);
		return;
	}

	/* 4. Validate embedded GMU firmware and assemble ShengGmuConfig. */
	NativeAdrenoFirmwareRules fwRules;
	memset(&fwRules, 0, sizeof(fwRules));
	fwRules.bytes = NUWA_GMU_FIRMWARE_BYTES;
	memcpy(fwRules.sha256, nuwa_gmu_firmware_sha256, 32u);
	NativeAdrenoFirmwareView fwView;
	memset(&fwView, 0, sizeof(fwView));
	st = NativeAdrenoFirmware::validate(
	    native_adreno_firmware_image, native_adreno_firmware_image_size, &fwRules, &fwView);
	if (st != kIOReturnSuccess) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gmuFw fail st=%x sz=%llu",
		         static_cast<unsigned>(st),
		         static_cast<unsigned long long>(native_adreno_firmware_image_size));
		publishExt(6, msg);
		return;
	}

	ShengGmuConfig gmuCfg;
	memset(&gmuCfg, 0, sizeof(gmuCfg));
	gmuCfg.chip_id = NUWA_GMU_CHIP_ID;
	gmuCfg.firmware = fwView.bytes;
	gmuCfg.firmware_bytes = fwView.length;
	gmuCfg.poll_budget = 1000u;
	ShengGmuMemory *cfgMems[5] = {
	    &gmuCfg.icache, &gmuCfg.dummy, &gmuCfg.debug, &gmuCfg.log, &gmuCfg.hfi
	};
	for (unsigned i = 0; i < 5u; ++i) {
		cfgMems[i]->cpu = reinterpret_cast<volatile uint32_t *>(gPayloadMap[i]->getVirtualAddress());
		cfgMems[i]->bytes = static_cast<size_t>(payloads[i].bytes);
		cfgMems[i]->iova = payloads[i].iova;
	}

	/* 5. Execute ShengGmuColdStart (firmware load + CM3 boot + HFI startup exchange). */
	ShengGmuStartupLimits limits{200u, 100u, 200000u, 1000000u};
	ShengGmuStartupResult coldRes;
	memset(&coldRes, 0, sizeof(coldRes));
	const ShengGmuStatus coldSt = ShengGmuColdStart(&gGmuDev, &gmuCfg, &gStartupCfg, &limits, &coldRes);

	char row5[48];
	snprintf(row5, sizeof(row5), "gmu st=%d ph=%u fw=%u hfi=%u ps=%d sg=%u",
	         static_cast<int>(coldSt), coldRes.load.phase,
	         coldRes.load.firmware_ready_observed, coldRes.load.hfi_ready_observed,
	         static_cast<int>(coldRes.protocol_status), coldRes.protocol.stage);
	publishExt(6, row5);

	char row6[48];
	if (coldSt == ShengGmuSuccess) {
		snprintf(row6, sizeof(row6), "gmu fi=%x hs=%x ao=%x cm3=%x",
		         coldRes.load.firmware_init_result, coldRes.load.hfi_status,
		         coldRes.load.ao_fault_status, coldRes.load.cm3_fault_status);
	} else {
		const uint32_t gfsr = mmioRead32(smmu, 0x48u);
		const uint32_t idr1 = mmioRead32(smmu, 0x24u);
		const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
		const uint32_t pageBytes = 1u << pageShift;
		const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
		const uint32_t cb1Off = numPages * pageBytes + pageBytes;
		uint32_t cb1Fsr = 0, cb1FarLo = 0;
		if (cb1Off + 0x64u <= kKgslSmmuSize) {
			cb1Fsr = mmioRead32(smmu, cb1Off + 0x58u);
			cb1FarLo = mmioRead32(smmu, cb1Off + 0x60u);
		}
		snprintf(row6, sizeof(row6), "gmu fi=%x gf=%x f1=%x far=%x",
		         coldRes.load.firmware_init_result, gfsr, cb1Fsr, cb1FarLo);
	}
	publishExt(7, row6);

	/* 6. Clear MMU-500 CB0 CPRE (errata 841119/826419: ACTLR = 0x301 + TLBIALL) & build GPU SMMU context. */
	{
		const uint32_t idr1 = mmioRead32(smmu, 0x24u);
		const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
		const uint32_t pageBytes = 1u << pageShift;
		const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
		const uint32_t cb0Off = numPages * pageBytes;
		if (cb0Off + 0x800u <= kKgslSmmuSize) {
			mmioWrite32(smmu, cb0Off + 0x004u, 0x00000301u);
			__asm__ volatile("dsb sy" ::: "memory");
			mmioWrite32(smmu, cb0Off + 0x618u, 0u);
			mmioWrite32(smmu, cb0Off + 0x7f0u, 0u);
			__asm__ volatile("dsb sy" ::: "memory");
			for (unsigned i = 0; i < 1000u && (mmioRead32(smmu, cb0Off + 0x7f4u) & 1u); ++i) {
				IODelay(1);
			}
		}
	}
	NativeAdrenoGmuContextReport gpuCtxRep;
	memset(&gpuCtxRep, 0, sizeof(gpuCtxRep));
	const IOReturn gpuCtxSt = NativeAdrenoGpuContextBringup(
	    smmu, kKgslSmmuSize, 0u, 2u, 0u, nuwa_gpu_smmu_sids[0],
	    2u, nuwa_gpu_smmu_sids[1], nullptr, &gpuCtxRep);

	char wide1[112];
	snprintf(wide1, sizeof(wide1),
	         "gpuC st=%x s=%u ias=%u oas=%u sp=%u sqe=%llu tt=%llx",
	         static_cast<unsigned>(gpuCtxSt), gpuCtxRep.step,
	         NativeAdrenoGpuContextInputBits(), gpuCtxRep.output_bits,
	         gpuCtxRep.spans,
	         static_cast<unsigned long long>(native_adreno_sqe_firmware_image_size),
	         static_cast<unsigned long long>(gpuCtxRep.ttbr0));
	publishWide(1, wide1);
	IOLog("nuwa-gpu-step3: %s | %s | %s\n", row5, row6, wide1);

	if (mode < 4u || coldSt != ShengGmuSuccess || gpuCtxSt != kIOReturnSuccess) {
		return;
	}

	/* 7. Step 4: HFI GX Perf Vote + GMU OOB GPU_SET + A740 hw_init + SQE/Ring/CP + Publish. */
	volatile uint8_t *gmuBase = reinterpret_cast<volatile uint8_t *>(gGmuWinMap[ShengGmuCore]->getVirtualAddress());
	volatile uint8_t *gpuBase = reinterpret_cast<volatile uint8_t *>(gGmuWinMap[ShengGmuGpu]->getVirtualAddress());

	auto gmuWrite = [&](uint32_t dwordReg, uint32_t val) {
		mmioWrite32(gmuBase, dwordReg * 4u - NUWA_GMU_CORE_GPU_DELTA, val);
	};
	auto gmuRead = [&](uint32_t dwordReg) -> uint32_t {
		return mmioRead32(gmuBase, dwordReg * 4u - NUWA_GMU_CORE_GPU_DELTA);
	};
	auto gpuWrite = [&](uint32_t dwordReg, uint32_t val) {
		mmioWrite32(gpuBase, dwordReg * 4u, val);
	};
	auto gpuWrite64 = [&](uint32_t dwordReg, uint64_t val) {
		mmioWrite32(gpuBase, dwordReg * 4u, static_cast<uint32_t>(val));
		mmioWrite32(gpuBase, (dwordReg + 1u) * 4u, static_cast<uint32_t>(val >> 32));
	};
	auto gpuRead = [&](uint32_t dwordReg) -> uint32_t {
		return mmioRead32(gpuBase, dwordReg * 4u);
	};

	/* 7.1 Clear GMU2HOST intr & vote GX OPP 1 (220 MHz) + BW 1 via HFI_H2F_MSG_GX_BW_PERF_VOTE (30). */
	constexpr uint32_t kRegGmu2HostIntrClr = 0x1f991u;
	constexpr uint32_t kRegGmuSptpracPwrClkStatus = 0x1f8d0u;
	gmuWrite(kRegGmu2HostIntrClr, ~0u);
	uint32_t gxVote[3] = {1u, 1u, 1u};
	uint32_t ackBuf[16] = {};
	size_t ackWords = 0;
	uint32_t fwErr = 0;
	auto hfiWait = [](void *) -> int { IODelay(100); return 0; };
	const AdrenoHfiStatus voteSt = AdrenoHfiExchange(
	    &gGmuDev.hfi, 30u, gxVote, 3u, 500u, hfiWait, ackBuf, 16u, &ackWords, &fwErr);

	/* 7.2 OOB GMU_OOB_GPU_SET (A740 non-legacy: set=bit30, ack=bit31, clr=bit31). */
	gmuWrite(REG_GMU_HOST2GMU_INTR_SET, 1u << 30);
	bool oobOk = false;
	for (unsigned i = 0; i < 500u; ++i) {
		if ((gmuRead(REG_GMU_GMU2HOST_INTR_INFO) & (1u << 31)) != 0u) {
			oobOk = true;
			break;
		}
		IODelay(100);
	}
	if (oobOk) {
		gmuWrite(kRegGmu2HostIntrClr, 1u << 31);
	}
	uint32_t gxPwrSt = gmuRead(kRegGmuSptpracPwrClkStatus);
	for (unsigned i = 0; oobOk && (gxPwrSt & 3u) != 0u && i < 100u; ++i) {
		IODelay(100);
		gxPwrSt = gmuRead(kRegGmuSptpracPwrClkStatus);
	}

	if (voteSt != AdrenoHfiSuccess || !oobOk || (gxPwrSt & 3u) != 0u) {
		snprintf(wide1, sizeof(wide1),
		         "gpu4 gx fail vote=%d(fe=%x) oob=%u pwr=%x ias=%u",
		         static_cast<int>(voteSt), fwErr, oobOk ? 1u : 0u, gxPwrSt,
		         NativeAdrenoGpuContextInputBits());
		publishWide(1, wide1);
		IOLog("nuwa-gpu-step4: %s\n", wide1);
		return;
	}

	gGpuWin.bytes = nuwa_gmu_window_bytes[ShengGmuGpu];
	__atomic_store_n(&gGpuWin.base, gpuBase, __ATOMIC_RELEASE);
	__atomic_store_n(&nuwa_gpu_mmio_bytes, gGpuWin.bytes, __ATOMIC_RELAXED);
	__atomic_store_n(&nuwa_gpu_mmio_base, gpuBase, __ATOMIC_RELEASE);

	/* 7.3 A740 hw_init (pinned from a6xx_gpu.c + NativeAdrenoA740HwInit.h). */
	gpuWrite(A740_GBIF_HALT, 0u);
	(void)gpuRead(A740_GBIF_HALT);
	gpuWrite(A740_RBBM_GBIF_HALT, 0u);
	(void)gpuRead(A740_RBBM_GBIF_HALT);
	gpuWrite(A740_RBBM_SECVID_TSB_CNTL, 0u);
	gpuWrite64(A740_RBBM_SECVID_TSB_TRUSTED_BASE, 0ULL);
	gpuWrite(A740_RBBM_SECVID_TSB_TRUSTED_SIZE, 0u);

	for (unsigned i = 0; i < NATIVE_ADRENO_A740_HWCG_COUNT; ++i) {
		gpuWrite(NativeAdrenoA740Hwcg[i][0], NativeAdrenoA740Hwcg[i][1]);
	}
	gmuWrite(A740_GPU_GMU_AO_GMU_CGC_MODE_CNTL, 0x00020202u);
	gmuWrite(A740_GPU_GMU_AO_GMU_CGC_DELAY_CNTL, 0x00010111u);
	gmuWrite(A740_GPU_GMU_AO_GMU_CGC_HYST_CNTL, 0x00005555u);

	gpuWrite(A740_RBBM_GBIF_CLIENT_QOS_CNTL, 0x02120212u);
	gpuWrite(A740_UCHE_GBIF_GX_CONFIG, 0x010240e0u);
	gpuWrite(A740_RBBM_PERFCTR_GPU_BUSY_MASKED, 0xffffffffu);
	constexpr uint64_t kUcheTrapBase = 0x1fffffffff000ULL;
	constexpr uint64_t kGmemBase = 0x01000000ULL;
	constexpr uint32_t kGmemBytes = 3u * 1024u * 1024u;
	gpuWrite64(A740_UCHE_TRAP_BASE, kUcheTrapBase);
	gpuWrite64(A740_UCHE_WRITE_THRU_BASE, kUcheTrapBase);
	gpuWrite64(A740_UCHE_GMEM_RANGE_MIN, kGmemBase);
	gpuWrite64(A740_UCHE_GMEM_RANGE_MAX, kGmemBase + kGmemBytes - 1ULL);
	gpuWrite(A740_UCHE_CACHE_WAYS, 1u << 23);
	gpuWrite(A740_CP_AHB_CNTL, 1u);
	gpuWrite(A740_RBBM_PERFCTR_CNTL, 1u);

	/* SM8550 UBWC 4.0: HBB=16 (hbb_lo=3, hbb_hi=0), swizzle=lvl2|lvl3, amsbc=1, macrotile=8ch(1). */
	gpuWrite(A740_RB_NC_MODE_CNTL, (1u << 11) | (1u << 4) | (3u << 1));
	gpuWrite(A740_TPL1_NC_MODE_CNTL, 3u << 1);
	gpuWrite(A740_SP_NC_MODE_CNTL, (2u << 4) | (3u << 1));
	for (uint32_t pipe = 1u; pipe <= 2u; ++pipe) {
		gpuWrite(A740_CP_APERTURE_CNTL_HOST, pipe << 12);
		gpuWrite(A740_GRAS_NC_MODE_CNTL, 3u << 5);
	}
	gpuWrite(A740_CP_APERTURE_CNTL_HOST, 0u);
	gpuWrite(A740_UCHE_MODE_CNTL, 3u << 21);
	gpuWrite(A740_RBBM_NC_MODE_CNTL, 1u);

	gpuWrite(A740_RBBM_INTERFACE_HANG_INT_CNTL, (1u << 30) | 0xcfffffu);
	gpuWrite(A740_UCHE_CLIENT_PF, (1u << 7) | 1u);
	gpuWrite(A740_CP_PROTECT_CNTL, 0x0000000Bu);
	for (unsigned i = 0; i < NATIVE_ADRENO_A740_PROTECT_COUNT; ++i) {
		gpuWrite(A740_CP_PROTECT + NativeAdrenoA740Protect[i][0], NativeAdrenoA740Protect[i][1]);
	}
	gpuWrite(A740_UCHE_CMDQ_CONFIG, (6u << 16) | (6u << 12) | (9u << 8) | (1u << 3) | (1u << 2) | 2u);
	gpuWrite(A740_CP_APRIV_CNTL, 0x6fu);
	gpuWrite(A740_CP_BV_APRIV_CNTL, 0x0fu);
	gpuWrite(A740_CP_LPAC_APRIV_CNTL, 0x0fu);
	gpuWrite(A740_RB_CMP_DBG_ECO_CNTL, gpuRead(A740_RB_CMP_DBG_ECO_CNTL) | (1u << 11));
	gpuWrite(A740_RBBM_INT_0_MASK, 0u);

	/* 7.4 Map kernel GPU BOs [0..3] (sqe, ring, memptrs, pwrup) as Normal NC and upload SQE. */
	NativeAdrenoGpuBuffer gpuBufs[GpuBufferCount];
	memset(gpuBufs, 0, sizeof(gpuBufs));
	st = NativeAdrenoGpuContextBuffers(gpuBufs);
	if (st != kIOReturnSuccess) {
		snprintf(wide1, sizeof(wide1), "gpu4 bufs fail st=%x", static_cast<unsigned>(st));
		publishWide(1, wide1);
		return;
	}
	for (unsigned i = 0; i < 4u; ++i) {
		gGpuBufMem[i] = IODeviceMemory::withRange(gpuBufs[i].physical, gpuBufs[i].bytes);
		gGpuBufMap[i] = gGpuBufMem[i] ? gGpuBufMem[i]->map(kIOMapAnywhere | kIOMapWriteCombineCache) : nullptr;
		if (!gGpuBufMap[i] || !gGpuBufMap[i]->getVirtualAddress() ||
		    gGpuBufMap[i]->getLength() < gpuBufs[i].bytes) {
			snprintf(wide1, sizeof(wide1), "gpu4 map%u fail", i);
			publishWide(1, wide1);
			return;
		}
	}
	if (native_adreno_sqe_firmware_image_size <= 4u ||
	    ((native_adreno_sqe_firmware_image_size - 4u) & 3u) != 0u ||
	    native_adreno_sqe_firmware_image_size - 4u > gpuBufs[0].bytes) {
		snprintf(wide1, sizeof(wide1), "gpu4 sqe sz bad %llu",
		         static_cast<unsigned long long>(native_adreno_sqe_firmware_image_size));
		publishWide(1, wide1);
		return;
	}
	auto zeroWords = [](volatile uint32_t *dst, size_t bytes) {
		for (size_t i = 0; i < bytes / 4u; ++i) {
			dst[i] = 0u;
		}
	};
	volatile uint32_t *sqeWords = reinterpret_cast<volatile uint32_t *>(gGpuBufMap[0]->getVirtualAddress());
	volatile uint32_t *ringWords = reinterpret_cast<volatile uint32_t *>(gGpuBufMap[1]->getVirtualAddress());
	volatile uint32_t *memptrsWords = reinterpret_cast<volatile uint32_t *>(gGpuBufMap[2]->getVirtualAddress());
	volatile uint32_t *pwrupWords = reinterpret_cast<volatile uint32_t *>(gGpuBufMap[3]->getVirtualAddress());
	void *ringPtr = reinterpret_cast<void *>(gGpuBufMap[1]->getVirtualAddress());
	void *memptrsPtr = reinterpret_cast<void *>(gGpuBufMap[2]->getVirtualAddress());
	zeroWords(sqeWords, gpuBufs[0].bytes);
	const uint8_t *sqeSrc = native_adreno_sqe_firmware_image + 4;
	const size_t sqeCopyBytes = static_cast<size_t>(native_adreno_sqe_firmware_image_size - 4u);
	for (size_t off = 0; off < sqeCopyBytes; off += 4u) {
		sqeWords[off / 4u] = readLe32(sqeSrc + off);
	}
	zeroWords(ringWords, gpuBufs[1].bytes);
	zeroWords(memptrsWords, gpuBufs[2].bytes);
	zeroWords(pwrupWords, gpuBufs[3].bytes);
	__asm__ volatile("dsb sy" ::: "memory");

	/* 7.5 Attach NativeAdrenoRing, start SQE, build pwrup reglist, run CP_ME_INIT & wait fence! */
	auto ringWrite32 = [](void *c, uint32_t reg, uint32_t val) -> int {
		NuwaGpuWindow *w = static_cast<NuwaGpuWindow *>(c);
		if (!w || !w->base || size_t(reg) * 4u + 4u > w->bytes) return 1;
		mmioWrite32(w->base, reg * 4u, val);
		return 0;
	};
	auto ringRead32 = [](void *c, uint32_t reg, uint32_t *val) -> int {
		NuwaGpuWindow *w = static_cast<NuwaGpuWindow *>(c);
		if (!w || !w->base || !val || size_t(reg) * 4u + 4u > w->bytes) return 1;
		*val = mmioRead32(w->base, reg * 4u);
		return 0;
	};
	auto ringBarrier = [](void *) -> int {
		__asm__ volatile("dsb sy" ::: "memory");
		return 0;
	};
	auto ringPublish = [](void *, const volatile uint32_t *, size_t) -> int {
		__asm__ volatile("dsb sy" ::: "memory");
		return 0;
	};
	auto ringAcquire = [](void *, volatile uint32_t *, size_t) -> int {
		__asm__ volatile("dmb ld" ::: "memory");
		return 0;
	};
	auto ringNowUs = [](void *) -> uint64_t {
		uint64_t us = 0;
		(void)NativeAdrenoKernelTime::now_us(nullptr, &us);
		return us;
	};

	gRingIo = {&gGpuWin, ringWrite32, ringRead32, ringBarrier, nullptr, nullptr};
	gRingCache = {nullptr, ringPublish, ringAcquire};
	gRingClock = {nullptr, ringNowUs, ringIdle};

	gpuWrite64(A740_CP_BV_RB_RPTR_ADDR, gpuBufs[2].iova + 8u);
	IOReturn cpSt = gRing.attach(&gRingIo, &gRingCache,
	                             ringPtr, gpuBufs[1].bytes, gpuBufs[1].iova,
	                             memptrsPtr, gpuBufs[2].bytes, gpuBufs[2].iova);
	size_t pwrupWritten = 0;
	if (cpSt == kIOReturnSuccess) {
		gpuWrite64(A740_CP_SQE_INSTR_BASE, gpuBufs[0].iova);
		__asm__ volatile("dsb sy" ::: "memory");
		gpuWrite(A740_CP_SQE_CNTL, 1u);
		__asm__ volatile("dsb sy" ::: "memory");
		alignas(4) uint8_t pwrupStage[512];
		memset(pwrupStage, 0, sizeof(pwrupStage));
		cpSt = NativeAdrenoPwrupList::buildA740(ringRead32, &gGpuWin, pwrupStage, sizeof(pwrupStage), &pwrupWritten);
		if (cpSt == kIOReturnSuccess && pwrupWritten <= gpuBufs[3].bytes) {
			for (size_t off = 0; off + 4u <= pwrupWritten; off += 4u) {
				pwrupWords[off / 4u] = readLe32(pwrupStage + off);
			}
		}
		__asm__ volatile("dsb sy" ::: "memory");
	}
	uint32_t startFence = 0;
	NativeAdrenoRingFence waitRes = NativeAdrenoRingFenceArgument;
	if (cpSt == kIOReturnSuccess) {
		NativeAdrenoCpInitConfig cpCfg{gpuBufs[0].iova, gpuBufs[3].iova, true};
		cpSt = gCpInit.run(&gRingIo, &gRing, &cpCfg, &startFence, true);
		if (cpSt == kIOReturnSuccess) {
			waitRes = gRing.wait(startFence, &gRingClock, 500000u, nullptr);
		}
	}
	if (mode >= 5u && cpSt == kIOReturnSuccess && waitRes == NativeAdrenoRingFenceComplete) {
		(void)loadZapShaderAndUnsecure();
		/* Open GPU CP SMMU aperture (QCOM_SCM_SVC_MP=0x0c, CMD=0x1b, CB0) so NativeAdrenoPublish
		 * activates hardware CP ring per-process TTBR0 switching (tableMode = 2, no GPU-idle stalls). */
		const ScmRes ap = qcomScmSmc(0x42000c1bULL, 0x04ULL,
		                             0xffff0000ULL, 0xffffffffULL, 0xffffffffULL, 0xffffffffULL);
		native_adreno_cp_aperture[0] = 1u;
		native_adreno_cp_aperture[1] = static_cast<uint32_t>(ap.a0 ? ap.a0 : static_cast<int64_t>(ap.a1));
	}
	const uint32_t rbbmSt = gpuRead(A740_RBBM_STATUS);
	const uint32_t cpFault = gpuRead(A740_CP_HW_FAULT);
	const uint32_t obsFence = *reinterpret_cast<volatile uint32_t *>(static_cast<uint8_t *>(memptrsPtr) + 4u);

	IOReturn pubSt = kIOReturnNotReady;
	if (cpSt == kIOReturnSuccess && waitRes == NativeAdrenoRingFenceComplete) {
		const unsigned ias = NativeAdrenoGpuContextInputBits();
		pubSt = gSubmit.attach(NativeAdrenoGpuContextVm(), &gRing);
		if (pubSt == kIOReturnSuccess) {
			memset(&gAbiInfo, 0, sizeof(gAbiInfo));
			gAbiInfo.chip_id = NUWA_GMU_CHIP_ID;
			gAbiInfo.gmem_bytes = kGmemBytes;
			gAbiInfo.gmem_base = kGmemBase;
			gAbiInfo.uche_trap_base = kUcheTrapBase;
			gAbiInfo.va_start = GpuClientVaStart;
			gAbiInfo.va_size = (ias > 32u && ias <= 48u) ? ((1ULL << ias) - GpuClientVaStart) : 0ULL;
			gAbiInfo.highest_bank_bit = 16u;
			gAbiInfo.ubwc_swizzle = 6u;
			gAbiInfo.macrotile_mode = 1u;
			gAbiInfo.ubwc_version = 4u;
			gAbiInfo.flags = NativeAdrenoDeviceClientIova;
			/* Probe SM8550 hardware GPU IO-coherence (eliminates ~60 ms/frame CPU cache flushes). */
			runGpuCoherenceProbe(NativeAdrenoGpuContextVm());
			native_adreno_wc_enabled = 0u;
			gTimerIo = {&gGpuWin, ringRead32};
			const IOReturn timerSt = gTimer.attach(&gTimerIo, NativeAdrenoTimeCp);
			pubSt = native_adreno_publish(NativeAdrenoGpuContextVm(), &gSubmit, &gRing,
			                              &gRingClock, (timerSt == kIOReturnSuccess) ? &gTimer : nullptr,
			                              &gAbiInfo, ias, gpuCtxRep.output_bits);
		}
	}

	int accSt = -1;
	if (mode >= 5u && pubSt == kIOReturnSuccess) {
		static bool gAccMetaRegistered = false;
		const OSReturn kextSt = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
		if (kextSt != kOSReturnSuccess) {
			accSt = 1;
		} else {
			if (!gAccMetaRegistered) {
				void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
				if (!handle) {
					accSt = 2;
				} else {
					nuwa_adreno_acc_static_init();
					if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
						accSt = 3;
					} else {
						gAccMetaRegistered = true;
					}
				}
			}
			if (gAccMetaRegistered) {
				IOService *acc = native_adreno_accelerator_allocate();
				IOService *plat = IOService::getPlatform();
				if (!acc || !plat) {
					if (acc) acc->release();
					accSt = 4;
				} else if (!acc->init()) {
					acc->release();
					accSt = 5;
				} else {
					acc->setName("AGXAccelerator");
					acc->setProperty("MetalPluginName", "NativeAdrenoMetal");
					acc->setProperty("MetalPluginClassName", "NativeAdrenoMetalDevice");
					acc->setProperty("IOClass", "AGXAccelerator");
					acc->setProperty("NativeSandboxGrantProcess",
					                 "backboardd,SpringBoard,iconservicesagen,iconservicesagent,Preferences,MobileSafari,kbd,InputUI,MobilePhone,MobileSlideShow,chronod,"
					                 "com.apple.WebKit,com.apple.WebKit.GPU,com.apple.WebKit.WebContent,com.apple.WebKit.Networking,"
					                 "PosterBoard,CollectionsPoste,CollectionsPoster,LegacyPoster,AegirPoster,KaleidoscopePost,KaleidoscopePoster,PhotosPosterProv,PhotosPosterProvider,"
					                 "GradientPosterEx,GradientPosterExtension,EmojiPosterExten,EmojiPosterExtension,PridePosterExten,PridePosterExtension,"
					                 "UnityPosterExten,UnityPosterExtension,ExtragalacticPos,ExtragalacticPoster,WallpaperPosterE,WallpaperPosterExtension,"
					                 "WidgetRenderer_D,WidgetRenderer_S,WidgetRenderer_Default,WidgetRenderer_System,WeatherWidget,CalendarWidgetEx,CalendarWidgetExtension,"
					                 "ClockWidget,ClockWidgetExten,ClockWidgetExtension,NotesWidget,PhotosWidget,FilesWidget,"
					                 "BatteriesWidget,TipsWidget,StocksWidget,SiriSuggestionsW,SiriSuggestionsWidget,"
					                 "NewsToday2,RemindersWidgetE,RemindersWidgetExtension,ShortcutsWidgetE,ShortcutsWidgetExtension,ContactsWidget,"
					                 "MobileNotes,MobileTimer,MobileCal,Weather,Files,Maps,Books,Music,Tips,Reminders,Contacts,Shortcuts,VoiceMemos,Calculator,Spotlight");
					acc->setProperty("NativeSandboxGrantEntitlement",
					                 "com.apple.security.ts.opengl-or-metal,com.apple.posterkit.provider");
					if (!acc->attach(plat)) {
						acc->release();
						accSt = 6;
					} else if (!acc->start(plat)) {
						acc->detach(plat);
						acc->release();
						accSt = 7;
					} else {
						acc->registerService();
						acc->release();
						accSt = 0;
						startGpuDcvs();
					}
				}
			}
		}
	}

	snprintf(row6, sizeof(row6), "cp st=%x w=%d f=%u/%u z=%d/%llx p=%x",
	         static_cast<unsigned>(cpSt), static_cast<int>(waitRes),
	         obsFence, startFence, gZapStage, static_cast<unsigned long long>(gZapSmcRes),
	         static_cast<unsigned>(pubSt));
	publishExt(7, row6);

	snprintf(wide1, sizeof(wide1),
	         "gpu5 gx=%x rbbm=%x flt=%x pw=%zu ias=%u pub=%x acc=%d",
	         gxPwrSt, rbbmSt, cpFault, pwrupWritten,
	         NativeAdrenoGpuContextInputBits(), static_cast<unsigned>(pubSt), accSt);
	publishWide(1, wide1);
	IOLog("nuwa-gpu-step5: %s | %s\n", row6, wide1);
}

static void probeSmmuAndGmu(uint32_t mode) {
	/* 1. Enable GCC_GPU_CFG_AHB_CLK (+ memnoc/axi) before touching GPUCC. */
	IODeviceMemory *gccMem = IODeviceMemory::withRange(kGccBase, kGccSize);
	if (!gccMem) {
		publishExt(6, "gcc: mem failed");
		return;
	}
	IOMemoryMap *gccMap = gccMem->map(kIOMapInhibitCache);
	if (!gccMap || !gccMap->getVirtualAddress() || gccMap->getLength() < kGccSize) {
		if (gccMap) gccMap->release();
		gccMem->release();
		publishExt(6, "gcc: map failed");
		return;
	}
	volatile uint8_t *gcc = reinterpret_cast<volatile uint8_t *>(gccMap->getVirtualAddress());
	uint32_t ahbVal = 0, memnocVal = 0, axiVal = 0;
	bool gccOk = enableCbcr(gcc, kGccGpuCfgAhbCbcr, &ahbVal);
	if (mode >= 3u) {
		uint32_t gpllVote = mmioRead32(gcc, kGccGpuGpll0VoteReg);
		if ((gpllVote & kGccGpuGpll0Bit) == 0u) {
			mmioWrite32(gcc, kGccGpuGpll0VoteReg, gpllVote | kGccGpuGpll0Bit);
			IODelay(20);
		}
		(void)enableCbcr(gcc, kGccGpuMemnocGfxCbcr, &memnocVal);
		(void)enableCbcr(gcc, kGccDdrssGpuAxiCbcr, &axiVal);
	}
	gccMap->release();
	gccMem->release();
	if (!gccOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gcc ahb fail v=%x", ahbVal);
		publishExt(6, msg);
		return;
	}

	/* 2. Enable GPUCC CX GDSC + GMU/AHB/HUB/SMMU clocks before touching SMMU/GMU. */
	IODeviceMemory *gpuccMem = IODeviceMemory::withRange(kGpuccBase, kGpuccSize);
	if (!gpuccMem) {
		publishExt(6, "gpucc: mem failed");
		return;
	}
	IOMemoryMap *gpuccMap = gpuccMem->map(kIOMapInhibitCache);
	if (!gpuccMap || !gpuccMap->getVirtualAddress() || gpuccMap->getLength() < kGpuccSize) {
		if (gpuccMap) gpuccMap->release();
		gpuccMem->release();
		publishExt(6, "gpucc: map failed");
		return;
	}
	volatile uint8_t *gpucc = reinterpret_cast<volatile uint8_t *>(gpuccMap->getVirtualAddress());
	uint32_t vCxoAon = 0, vDemet = 0, vGdsc = 0, vAhb = 0, vGmu = 0, vCxo = 0, vSmmu = 0;
	uint32_t vHubAon = 0, vHubCx = 0;
	(void)enableCbcr(gpucc, kGpuccCxoAonCbcr, &vCxoAon);
	(void)enableCbcr(gpucc, kGpuccDemetCbcr, &vDemet);
	bool gdscOk = enableGdsc(gpucc, kGpuccCxGdscr, &vGdsc);
	(void)enableCbcr(gpucc, kGpuccAhbCbcr, &vAhb);
	if (mode >= 3u) {
		/* Set gpu_cc_gmu_clk_src (0x9318) & gpu_cc_hub_clk_src (0x93ec) to GPLL0 (600 MHz, sel=5) / 3 (hid_div=5) = 200 MHz. */
		(void)configureRcg2(gpucc, kGpuccGmuCmdRcgr, 5u, 5u);
		(void)configureRcg2(gpucc, kGpuccHubCmdRcgr, 5u, 5u);
	}
	bool gmuClkOk = enableCbcr(gpucc, kGpuccCxGmuCbcr, &vGmu);
	(void)enableCbcr(gpucc, kGpuccCxoCbcr, &vCxo);
	if (mode >= 3u) {
		(void)enableCbcr(gpucc, kGpuccHubAonCbcr, &vHubAon);
		(void)enableCbcr(gpucc, kGpuccHubCxIntCbcr, &vHubCx);
	}
	bool smmuClkOk = enableCbcr(gpucc, kGpuccHlos1VoteSmmuCbcr, &vSmmu);
	gpuccMap->release();
	gpuccMem->release();

	if (!gdscOk || !smmuClkOk) {
		char msg[48];
		snprintf(msg, sizeof(msg), "gpucc fail gd=%x sm=%x gm=%x", vGdsc, vSmmu, vGmu);
		publishExt(6, msg);
		IOLog("nuwa-gpu-probe: %s (ahb=%x cxo=%x)\n", msg, vAhb, vCxo);
		return;
	}

	/* 3. Map KGSL-SMMU (0x03da0000); retain RW mapping forever for mode >= 3. */
	IOOptionBits smmuOpts = (mode >= 3u) ? kIOMapInhibitCache : (kIOMapInhibitCache | kIOMapReadOnly);
	IODeviceMemory *smmuMem = IODeviceMemory::withRange(kKgslSmmuBase, kKgslSmmuSize);
	IOMemoryMap *smmuMap = smmuMem ? smmuMem->map(smmuOpts) : nullptr;
	if (!smmuMap || !smmuMap->getVirtualAddress() || smmuMap->getLength() < kKgslSmmuSize) {
		if (smmuMap) smmuMap->release();
		if (smmuMem) smmuMem->release();
		publishExt(6, "smmu: map failed");
		return;
	}
	volatile uint8_t *smmu = reinterpret_cast<volatile uint8_t *>(smmuMap->getVirtualAddress());

	if (mode >= 3u) {
		gSmmuMem = smmuMem;
		__atomic_store_n(&gSmmuMap, smmuMap, __ATOMIC_RELEASE);
		bringupGmuAndGpu(smmu, gmuClkOk, mode);
		return;
	}

	const uint32_t scr0 = mmioRead32(smmu, 0x00u);
	const uint32_t idr0 = mmioRead32(smmu, 0x20u);
	const uint32_t idr1 = mmioRead32(smmu, 0x24u);
	const uint32_t idr2 = mmioRead32(smmu, 0x28u);
	const uint32_t gfsr = mmioRead32(smmu, 0x48u);

	const unsigned numSmrg = idr0 & 0xffu;
	const unsigned exids = (idr0 >> 8) & 1u;
	const unsigned numCb = idr1 & 0xffu;
	const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
	const uint32_t pageBytes = 1u << pageShift;
	const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
	const uint32_t cbBase = numPages * pageBytes;

	unsigned freeSmr = 0;
	uint32_t usedCbMask = 0;
	char sidInfo[40];
	size_t sidPos = 0;
	sidInfo[0] = '\0';
	for (unsigned i = 0; i < numSmrg && i < 128u; ++i) {
		const uint32_t smr = mmioRead32(smmu, 0x800u + 4u * i);
		const uint32_t s2cr = mmioRead32(smmu, 0xc00u + 4u * i);
		const bool valid = exids ? ((s2cr & (1u << 10)) != 0u) : ((smr & (1u << 31)) != 0u);
		if (!valid) {
			freeSmr++;
		} else {
			const unsigned sid = smr & 0x7fffu;
			const unsigned cb = s2cr & 0xffu;
			if (cb < 32u) {
				usedCbMask |= (1u << cb);
			}
			if (sid <= 7u && sidPos + 8u < sizeof(sidInfo)) {
				int w = snprintf(sidInfo + sidPos, sizeof(sidInfo) - sidPos, "%u:%u ", sid, cb);
				if (w > 0) sidPos += static_cast<size_t>(w);
			}
		}
	}

	uint32_t activeCbMask = 0;
	unsigned freeCb = 0;
	for (unsigned b = 0; b < numCb && b < 32u; ++b) {
		const uint32_t cbOff = cbBase + b * pageBytes;
		if (cbOff + 0x4u <= kKgslSmmuSize) {
			const uint32_t sctlr = mmioRead32(smmu, cbOff);
			if (sctlr & 1u) {
				activeCbMask |= (1u << b);
			}
		}
		if (((usedCbMask | activeCbMask) & (1u << b)) == 0u) {
			freeCb++;
		}
	}
	smmuMap->release();
	smmuMem->release();

	char row5[48];
	snprintf(row5, sizeof(row5), "smmu cr0=%x id0=%x id1=%x gf=%x", scr0, idr0, idr1, gfsr);
	publishExt(6, row5);

	/* 4. Read-only GMU / RSCC / CX_MISC preflight. */
	uint32_t cm3Rst = 0xdeadbeefu, tcmRet = 0xdeadbeefu, rsccBusy = 0xdeadbeefu, hfiSt = 0xdeadbeefu;
	if (gmuClkOk) {
		IODeviceMemory *gmuMem = IODeviceMemory::withRange(kGmuCoreBase, kGmuCoreSize);
		IOMemoryMap *gmuMap = gmuMem ? gmuMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (gmuMap && gmuMap->getVirtualAddress() && gmuMap->getLength() >= kGmuCoreSize) {
			volatile uint8_t *gmu = reinterpret_cast<volatile uint8_t *>(gmuMap->getVirtualAddress());
			cm3Rst = mmioRead32(gmu, 0x1f800u * 4u - 0x6a000u);
			hfiSt = mmioRead32(gmu, 0x1f980u * 4u - 0x6a000u);
		}
		if (gmuMap) gmuMap->release();
		if (gmuMem) gmuMem->release();

		IODeviceMemory *cxMem = IODeviceMemory::withRange(kCxMiscBase, kCxMiscSize);
		IOMemoryMap *cxMap = cxMem ? cxMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (cxMap && cxMap->getVirtualAddress() && cxMap->getLength() >= kCxMiscSize) {
			volatile uint8_t *cx = reinterpret_cast<volatile uint8_t *>(cxMap->getVirtualAddress());
			tcmRet = mmioRead32(cx, 0x39u * 4u);
		}
		if (cxMap) cxMap->release();
		if (cxMem) cxMem->release();

		IODeviceMemory *rsccMem = IODeviceMemory::withRange(kRsccBase, kRsccSize);
		IOMemoryMap *rsccMap = rsccMem ? rsccMem->map(kIOMapInhibitCache | kIOMapReadOnly) : nullptr;
		if (rsccMap && rsccMap->getVirtualAddress() && rsccMap->getLength() >= kRsccSize) {
			volatile uint8_t *rscc = reinterpret_cast<volatile uint8_t *>(rsccMap->getVirtualAddress());
			rsccBusy = mmioRead32(rscc, 0x101u * 4u);
		}
		if (rsccMap) rsccMap->release();
		if (rsccMem) rsccMem->release();
	}

	char row6[48];
	snprintf(row6, sizeof(row6), "gmu rst=%x ret=%x rsc=%x hfi=%x", cm3Rst, tcmRet, rsccBusy, hfiSt);
	publishExt(7, row6);

	char wide1[112];
	snprintf(wide1, sizeof(wide1),
	         "smmu smr=%u/%u cb=%u/%u used=%x act=%x id2=%x sids=[%s]",
	         freeSmr, numSmrg, freeCb, numCb, usedCbMask, activeCbMask, idr2, sidInfo);
	publishWide(1, wide1);
	IOLog("nuwa-gpu-probe2: %s | %s | %s\n", row5, row6, wide1);
}

}  // namespace

extern "C" void nuwa_gpu_boot_diag_rows(char *r44, size_t n44, char *r45, size_t n45, char *r47, size_t n47) {
	if (r44 && n44) {
		uint32_t sub = 0, ret = 0, rbbm = 0, flt = 0, fsr = 0;
		(void)native_adreno_fences(&sub, &ret);
		volatile uint8_t *gpuBase = __atomic_load_n(&gGpuWin.base, __ATOMIC_ACQUIRE);
		if (gpuBase && gGpuWin.bytes >= 0x40000u) {
			rbbm = mmioRead32(gpuBase, A740_RBBM_STATUS * 4u);
			flt = mmioRead32(gpuBase, A740_CP_HW_FAULT * 4u);
		}
		IOMemoryMap *smmuMap = __atomic_load_n(&gSmmuMap, __ATOMIC_ACQUIRE);
		if (smmuMap && smmuMap->getVirtualAddress() && smmuMap->getLength() >= kKgslSmmuSize) {
			volatile uint8_t *smmu = reinterpret_cast<volatile uint8_t *>(smmuMap->getVirtualAddress());
			const uint32_t idr1 = mmioRead32(smmu, 0x24u);
			const unsigned pageShift = (idr1 >> 31) ? 16u : 12u;
			const uint32_t pageBytes = 1u << pageShift;
			const unsigned numPages = 1u << (((idr1 >> 28) & 7u) + 1u);
			const uint32_t cb0Off = numPages * pageBytes;
			if (cb0Off + 0x5cu <= kKgslSmmuSize) {
				fsr = mmioRead32(smmu, cb0Off + 0x58u);
			}
		}
		if (native_adreno_stall[0] != 0u) {
			snprintf(r44, n44, "GPU f=%u/%u rbbm=%x rp=%x/%x rem=%x w0=%x z=%d",
			         ret, sub, rbbm,
			         native_adreno_stall[2 + 8] & 0xffffu,
			         native_adreno_stall[2 + 9] & 0xffffu,
			         native_adreno_stall[2 + 12],
			         native_adreno_stall_mem[5],
			         gZapStage);
		} else {
			snprintf(r44, n44, "GPU f=%u/%u z=%d/%lld rbbm=%x flt=%x fsr=%x sw=%x/%x",
			         ret, sub, gZapStage, static_cast<long long>(gZapSmcRes), rbbm, flt, fsr,
			         native_adreno_table_switches[1], native_adreno_table_switches[6]);
		}
	}
	if (r45 && n45) {
		snprintf(r45, n45, "ADDON f=%d w=%d s=%d fl=%d e=%d m1=%d/%d m2=%d/%d dsp=%u/%u/%u/%u",
		         native_gpu_addon_files, native_gpu_addon_written, native_gpu_addon_same,
		         native_gpu_addon_failed, native_gpu_addon_error,
		         native_gpu_addon_stage, native_gpu_addon_status,
		         native_gpu_addon2_stage, native_gpu_addon2_status,
		         nuwa_dsp_cli, nuwa_dsp_vo, nuwa_dsp_vb, nuwa_sc_calls);
	}
	if (r47 && n47) {
		const char *rep = native_adreno_metal_diag.report[0] ? native_adreno_metal_diag.report
		                                                     : native_adreno_metal_diag.report2;
		snprintf(r47, n47, "MTL op=%u nr=%u c=%u s=%u/%x o=%.10s r=%.24s",
		         native_adreno_metal_diag.opens, native_adreno_metal_diag.name_reads,
		         native_adreno_metal_diag.calls, native_adreno_metal_diag.last_selector,
		         native_adreno_metal_diag.last_status, native_adreno_metal_diag.opener[0],
		         rep);
	}
}

extern "C" void nuwa_usb_debug_install(void) __attribute__((weak_import));
extern "C" void nuwa_aes_install(void) __attribute__((weak_import));

extern "C" void nuwa_gpu_probe_install(void) {
	uint32_t mode = 0;
	if (!PE_parse_boot_argn("nuwa-gpu-probe", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	probeCommandDb();
	if (mode >= 2u) {
		probeSmmuAndGmu(mode);
	}
	nuwa_cpufreq_install();
	if (nuwa_usb_debug_install) {
		nuwa_usb_debug_install();
	}
	if (nuwa_aes_install) {
		nuwa_aes_install();
	}
}

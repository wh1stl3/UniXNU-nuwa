/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 (nuwa) EPSS 3+4+1 CPU + L3 dynamic DVFS governor & Stage 1 read-only USB/DPU probes.
 * Hardware addresses verified from sm8550-xiaomi-nuwa.dts:
 *   L3     : 0x17d90000 (size 0x1000, vote @ 0x090, LUT @ 0x100)
 *   Silver : 0x17d91000 (size 0x1000, 3 CPUs: cpu0..2)
 *   Gold   : 0x17d92000 (size 0x1000, 4 CPUs: cpu3..6)
 *   Prime  : 0x17d93000 (size 0x1000, 1 CPU:  cpu7)
 */
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include "../nuwa-usb-debug/NuwaAutotestCore.h"
#include "NuwaCpuFreqPolicy.h"
#include <string.h>

extern "C" {
typedef struct processor *processor_t;
extern processor_t processor_array[64];
extern unsigned int processor_count;
extern void processor_cpu_load_info(processor_t processor, uint32_t ticks[4]);
extern volatile uint64_t nuwa_last_touch_ns;
extern volatile uint32_t native_touch_hid_reports __attribute__((weak_import));
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t native_gpu_dcvs[15];
extern volatile uint32_t vt_host_frames_out __attribute__((weak_import));
struct NuwaCpuMetalDiag {
	uint32_t opens, busy, bad, closes, reports, property_reads, foreign_opens, foreign_type;
	uint32_t name_reads, calls, last_selector, last_status;
};
extern struct NuwaCpuMetalDiag native_adreno_metal_diag;

char native_cpufreq_row[120] = "";
volatile uint32_t native_cpufreq_stage = 0;
volatile uint32_t nuwa_therm_cpu_cap_pct = 100u;
volatile uint32_t nuwa_therm_gpu_max_lvl = 8u;
volatile uint32_t nuwa_therm_level = 0u;

void nuwa_cpufreq_install(void);
void nuwa_cpufreq_set_step(const char *msg);
void nuwa_stage1_usb_dpu_probe(void);
void sheng_cpufreq_poll(void);
}

namespace {

constexpr uint64_t kEpssDomPhys[3] = {0x17d91000ULL, 0x17d92000ULL, 0x17d93000ULL};
constexpr uint32_t kEpssDomCpus[3] = {3u, 4u, 1u};
constexpr uint64_t kEpssL3Phys = 0x17d90000ULL;
constexpr size_t kEpssSize = 0x1000u;

constexpr uint32_t kRegEnable = 0x000u;
constexpr uint32_t kRegDomainState = 0x020u;
constexpr uint32_t kRegL3Vote = 0x090u;
constexpr uint32_t kRegDcvsCtrl = 0x0b0u;
constexpr uint32_t kRegFreqLut = 0x100u;
constexpr uint32_t kRegPerfState = 0x320u;
constexpr uint32_t kMaxLut = 40u;

struct EpssDom {
	IODeviceMemory *mem = nullptr;
	IOMemoryMap *map = nullptr;
	volatile uint8_t *base = nullptr;
	bool enabled = false;
	bool perCore = false;
	uint32_t cpus = 0;
	uint32_t rows = 0;
	uint32_t khz[kMaxLut] = {};
	uint32_t lutIdx[kMaxLut] = {};
	uint32_t cur = 0;
	uint32_t lowStreak = 0;
};

static EpssDom gDom[3];
static EpssDom gL3;
static uint32_t gCpuMode = 4u;
static uint32_t gCapKhz = 0u;
static uint32_t gBoostMs = 200u;
static uint32_t gBootBoostMs = 70000u;
static bool gTurbo = false;
static bool gStarted = false;
static volatile uint32_t gBootBoostActive = 0u;
static volatile uint32_t gDisplayPowered = 1u;
static char gStage1Tag[64] = "";

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
	uint32_t v = *reinterpret_cast<volatile uint32_t *>(base + off);
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
	__asm__ volatile("dmb st" ::: "memory");
	*reinterpret_cast<volatile uint32_t *>(base + off) = v;
	__asm__ volatile("dsb sy" ::: "memory");
}

static uint32_t lutKhz(uint32_t row) {
	const uint32_t src = (row >> 30) & 3u;
	const uint32_t lval = row & 0xffu;
	return src ? (19200u * lval) : 300000u;
}

static bool initEpssDom(EpssDom &d, uint64_t phys, uint32_t cpus, bool isL3) {
	d.cpus = cpus;
	d.mem = IODeviceMemory::withRange(phys, kEpssSize);
	d.map = d.mem ? d.mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (!d.map || !d.map->getVirtualAddress() || d.map->getLength() < kEpssSize) {
		if (d.map) { d.map->release(); d.map = nullptr; }
		if (d.mem) { d.mem->release(); d.mem = nullptr; }
		return false;
	}
	d.base = reinterpret_cast<volatile uint8_t *>(d.map->getVirtualAddress());
	if ((rd32(d.base, kRegEnable) & 1u) == 0u) {
		d.base = nullptr;
		d.map->release(); d.map = nullptr;
		d.mem->release(); d.mem = nullptr;
		return false;
	}
	d.perCore = !isL3 && ((rd32(d.base, kRegDcvsCtrl) & 1u) != 0u);
	uint32_t prevRawKhz = 0;
	for (uint32_t i = 0; i < kMaxLut; ++i) {
		const uint32_t row = rd32(d.base, kRegFreqLut + i * 4u);
		if (row == 0u) break;
		const uint32_t khz = lutKhz(row);
		if (i > 0u && khz == prevRawKhz) break;
		prevRawKhz = khz;
		if (khz < 19200u || khz > 3500000u) continue;
		const uint32_t coreCnt = (row >> 16) & 7u;
		if (!isL3 && !gTurbo && coreCnt == 1u) continue;
		if (!isL3 && gCapKhz && khz > gCapKhz && d.rows > 0u) continue;
		if (d.rows > 0u && khz < d.khz[d.rows - 1u]) continue;
		d.khz[d.rows] = khz;
		d.lutIdx[d.rows] = i;
		++d.rows;
	}
	if (d.rows < 2u) {
		d.base = nullptr;
		d.map->release(); d.map = nullptr;
		d.mem->release(); d.mem = nullptr;
		return false;
	}
	d.enabled = true;
	const uint32_t curMhz = (rd32(d.base, kRegDomainState) & 0xffu) * 19200u / 1000u;
	uint32_t initIdx = 0u;
	for (uint32_t i = 0; i < d.rows; ++i) {
		if (d.khz[i] <= curMhz * 1000u + 50000u) initIdx = i;
	}
	__atomic_store_n(&d.cur, initIdx, __ATOMIC_RELEASE);
	return true;
}

static uint32_t readStateMhz(const EpssDom &d) {
	if (!d.enabled || !d.base) return 0u;
	const uint32_t st = rd32(d.base, kRegDomainState) & 0xffu;
	return (st * 19200u) / 1000u;
}

static void writeLevel(EpssDom &d, uint32_t idx, bool isL3) {
	if (!d.enabled || !d.base || idx >= d.rows) return;
	const uint32_t hw = d.lutIdx[idx];
	if (isL3) {
		wr32(d.base, kRegL3Vote, hw);
	} else {
		wr32(d.base, kRegPerfState, hw);
		if (d.perCore) {
			for (uint32_t c = 1u; c < d.cpus; ++c) {
				wr32(d.base, kRegPerfState + c * 4u, hw);
			}
		}
	}
	__atomic_store_n(&d.cur, idx, __ATOMIC_RELEASE);
}

static uint32_t pickLevelAtOrAbove(const EpssDom &d, uint32_t needKhz) {
	for (uint32_t i = 0; i < d.rows; ++i) {
		if (d.khz[i] >= needKhz) return i;
	}
	return d.rows - 1u;
}

static void updateBannerRow() {
	static constexpr uint32_t kGpuMhz[9] = {0, 220, 295, 348, 401, 475, 550, 615, 680};
	const uint32_t m0 = gDom[0].enabled ? readStateMhz(gDom[0]) : 0u;
	const uint32_t m1 = gDom[1].enabled ? readStateMhz(gDom[1]) : 0u;
	const uint32_t m2 = gDom[2].enabled ? readStateMhz(gDom[2]) : 0u;
	const uint32_t l3Idx = __atomic_load_n(&gL3.cur, __ATOMIC_ACQUIRE);
	const uint32_t ml3 = (gL3.enabled && l3Idx < gL3.rows) ? (gL3.khz[l3Idx] / 1000u) : 0u;
	const uint32_t gl = native_gpu_dcvs[1];
	const uint32_t gm = (gl <= 8u) ? kGpuMhz[gl] : 0u;
	if (gStage1Tag[0]) {
		snprintf(native_cpufreq_row, sizeof(native_cpufreq_row),
		         "d%u/%u/%u L%u g%u(%u) | %.54s",
		         m0, m1, m2, ml3, gm, gl, gStage1Tag);
	} else {
		snprintf(native_cpufreq_row, sizeof(native_cpufreq_row),
		         "m%u%s d0:%u d1:%u d2:%u L3:%u gpu:%u(L%u,c%u,t%u)",
		         gCpuMode, gBootBoostActive ? "B" : "", m0, m1, m2, ml3, gm, gl,
		         native_gpu_dcvs[2], native_gpu_dcvs[13]);
	}
}

static void cpuFreqThread(void *, wait_result_t) {
	static constexpr uint32_t kDomCpuStart[3] = {0u, 3u, 7u};
	static constexpr uint32_t kDomCpuCount[3] = {3u, 4u, 1u};
	static constexpr uint32_t kRingLen = 3u; /* 3 * 16ms = ~48ms sliding window */
	uint32_t histBusy[kRingLen][8] = {};
	uint32_t histTot[kRingLen][8] = {};
	uint32_t ringIdx = 0u;
	bool ringWarm = false;

	uint64_t bootStartNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &bootStartNs);
	uint64_t prevLoopNs = bootStartNs;
	uint64_t quietNs[3] = {0ULL, 0ULL, 0ULL};
	int32_t domDeciC[3] = {0, 0, 0};
	int32_t pHotDeciC = 0;
	uint64_t touchEndNs = 0;
	uint64_t lastFlipNs = bootStartNs;
	uint32_t prevDispFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
	uint64_t lastVpuOutNs = 0ULL;
	uint32_t prevVpuOut = (&vt_host_frames_out != nullptr)
	                          ? __atomic_load_n(&vt_host_frames_out, __ATOMIC_RELAXED)
	                          : 0u;
	uint32_t prevTouchRep = (&native_touch_hid_reports != nullptr)
	                            ? __atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED)
	                            : 0u;

	uint32_t prevMetalCalls = native_adreno_metal_diag.calls;
	uint8_t gpuHist = 0;
	static constexpr uint64_t kTsensPhys[3] = { 0x0c271000ULL, 0x0c272000ULL, 0x0c273000ULL };
	IOMemoryMap *tsensMap[3] = { nullptr, nullptr, nullptr };
	volatile uint32_t *tsensVa[3] = { nullptr, nullptr, nullptr };
	for (unsigned i = 0; i < 3u; ++i) {
		if (IODeviceMemory *m = IODeviceMemory::withRange(kTsensPhys[i], 0x1000u)) {
			tsensMap[i] = m->map(kIOMapAnywhere | kIOMapInhibitCache);
			m->release();
			if (tsensMap[i]) {
				tsensVa[i] = reinterpret_cast<volatile uint32_t *>(tsensMap[i]->getVirtualAddress());
			}
		}
	}
	uint32_t thermTick = 0u;
	uint32_t thermLvl = 0u;
	unsigned idleSaveArg = 1u;
	(void)PE_parse_boot_argn("nuwa-cpufreq-idle-save", &idleSaveArg, sizeof(idleSaveArg));
	const bool idleSave = (idleSaveArg != 0u);
	bool quietIdle = false;
	uint32_t quietTicks = 0u;

	for (;;) {
		if ((thermTick++ & 0xfu) == 0u) {
			auto readMaxDeciC = [](volatile uint32_t *va, unsigned lo, unsigned hi) -> int32_t {
				if (!va) return -999;
				int32_t mx = -999;
				for (unsigned n = lo; n <= hi; ++n) {
					uint32_t v = va[(0x0a0u + 4u * n) / 4u];
					if (v & (1u << 21)) {
						int32_t t = static_cast<int32_t>(v & 0xfffu);
						if (t & 0x800) t |= ~0xfff;
						if (t > mx) mx = t;
					}
				}
				return mx;
			};
			int32_t cBig = readMaxDeciC(tsensVa[0], 1u, 15u);
			int32_t cLit = readMaxDeciC(tsensVa[1], 1u, 3u);
			int32_t gMax = readMaxDeciC(tsensVa[2], 1u, 8u);
			int32_t socMax = (cBig > cLit) ? cBig : cLit;
			if (gMax > socMax) socMax = gMax;
			domDeciC[0] = cLit;
			domDeciC[1] = cBig;
			domDeciC[2] = cBig;
			pHotDeciC = socMax;
			/* Smooth integer PI thermal controller (~256ms cadence):
			 * Target 78.0C (780 deciC), deadband < 75.0C decays integral smoothly;
			 * >= 95.0C hard safety clamp (30% CPU / L3 GPU). */
			static int32_t thermInt = 0; // integral term in deciC*ticks, clamped [0, 3000]
			uint32_t cpuCap = 100u;
			uint32_t gpuCap = 8u;
			if (socMax >= 950) {
				thermInt = 3000;
				cpuCap = 30u;
				gpuCap = 3u;
				thermLvl = 3u;
			} else if (socMax > 780) {
				const int32_t err = socMax - 780; // deciC above 78.0C
				thermInt += err;
				if (thermInt > 3000) thermInt = 3000;
				// Reduction percentage: P = err * 0.35 + I * 0.015 (clamped 0..70%)
				int32_t red = (err * 35) / 100 + (thermInt * 15) / 1000;
				if (red > 70) red = 70;
				if (red < 0) red = 0;
				cpuCap = static_cast<uint32_t>(100 - red);
				// Map cpuCap [30..100] smoothly to GPU max level [3..8]
				gpuCap = 3u + ((cpuCap - 30u) * 5u) / 70u;
				if (gpuCap > 8u) gpuCap = 8u;
				thermLvl = (cpuCap <= 45u) ? 3u : (cpuCap <= 70u) ? 2u : 1u;
			} else {
				if (socMax < 750 && thermInt > 0) {
					thermInt -= (750 - socMax);
					if (thermInt < 0) thermInt = 0;
				}
				int32_t red = (thermInt * 15) / 1000;
				if (red > 70) red = 70;
				cpuCap = static_cast<uint32_t>(100 - red);
				gpuCap = 3u + ((cpuCap - 30u) * 5u) / 70u;
				if (gpuCap > 8u) gpuCap = 8u;
				thermLvl = (red > 0) ? 1u : 0u;
			}
			__atomic_store_n(&nuwa_therm_level, thermLvl, __ATOMIC_RELAXED);
			__atomic_store_n(&nuwa_therm_cpu_cap_pct, cpuCap, __ATOMIC_RELAXED);
			__atomic_store_n(&nuwa_therm_gpu_max_lvl, gpuCap, __ATOMIC_RELAXED);
		}
		const uint32_t rawThermCapPct = __atomic_load_n(&nuwa_therm_cpu_cap_pct, __ATOMIC_RELAXED);
		IOSleep(quietIdle ? 32u : 16u);
		uint64_t nowNs = 0;
		absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
		const uint64_t dtNs = (nowNs > prevLoopNs) ? (nowNs - prevLoopNs) : 16000000ULL;
		prevLoopNs = nowNs;

		/* Boot boost & UI-ready guard: backend-agnostic display flip count (native_legacy_swapstat[11],
		 * works identically for CPU, GOP, and DPU direct scanout). Cap pre-UI CPU to 78% so peak
		 * boot + UFS + ADSP current never triggers low-battery PM8550B UVLO (t=13s reset). */
		const uint32_t dispFlips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
		if (dispFlips != prevDispFlips) {
			prevDispFlips = dispFlips;
			lastFlipNs = nowNs;
		}
		if (&vt_host_frames_out != nullptr) {
			const uint32_t curVpuOut = __atomic_load_n(&vt_host_frames_out, __ATOMIC_RELAXED);
			if (curVpuOut != prevVpuOut) {
				prevVpuOut = curVpuOut;
				lastVpuOutNs = nowNs;
			}
		}
		nuwa_trace_event(NUWA_TR_CPU, 1u, rawThermCapPct, dispFlips);
		const bool uiReady = (dispFlips > 3u);
		const uint32_t thermCapPct = (!uiReady && rawThermCapPct > 78u) ? 78u : rawThermCapPct;
		const bool bootBoost = (gBootBoostMs > 0u) && !uiReady &&
		                       (nowNs >= bootStartNs) &&
		                       ((nowNs - bootStartNs) < uint64_t(gBootBoostMs) * 1000000ULL);
		__atomic_store_n(&gBootBoostActive, bootBoost ? 1u : 0u, __ATOMIC_RELAXED);

		if (uiReady && &native_touch_hid_reports != nullptr) {
			const uint32_t curRep = __atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED);
			if (curRep != prevTouchRep) {
				prevTouchRep = curRep;
				touchEndNs = nowNs + uint64_t(gBoostMs) * 1000000ULL;
			}
		} else if (&native_touch_hid_reports != nullptr) {
			prevTouchRep = __atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED);
		}
		const uint64_t lastTouch = __atomic_load_n(&nuwa_last_touch_ns, __ATOMIC_RELAXED);
		const bool touchBoost = uiReady && (gBoostMs > 0u) &&
		                        ((touchEndNs && nowNs < touchEndNs) ||
		                         (lastTouch && nowNs >= lastTouch &&
		                          (nowNs - lastTouch) <= uint64_t(gBoostMs) * 1000000ULL));

		const uint32_t curCalls = native_adreno_metal_diag.calls;
		gpuHist = static_cast<uint8_t>(((gpuHist << 1) | (curCalls != prevMetalCalls ? 1u : 0u)) & 0x0fu);
		prevMetalCalls = curCalls;
		uint32_t gpuPop = 0;
		for (uint32_t b = 0; b < 4u; ++b) gpuPop += (gpuHist >> b) & 1u;
		const bool gpuFloor = (gpuPop >= 2u);

		/* Per-CPU busy/idle ticks over ~96ms sliding window (no XNU patch needed). */
		const uint32_t oldIdx = ringIdx;
		uint32_t cpuUtilPm[8] = {};
		const unsigned int ncpu = processor_count < 8u ? processor_count : 8u;
		for (unsigned int c = 0; c < ncpu; ++c) {
			processor_t pr = processor_array[c];
			uint32_t ticks[4] = {};
			if (pr) {
				processor_cpu_load_info(pr, ticks);
			}
			const uint32_t busy = ticks[0] + ticks[1] + ticks[3]; /* user + sys + nice */
			const uint32_t tot = busy + ticks[2];                 /* + idle */
			if (ringWarm) {
				const uint32_t dBusy = busy - histBusy[oldIdx][c];
				const uint32_t dTot = tot - histTot[oldIdx][c];
				if (dTot > 0u) {
					uint32_t u = (dBusy * 1000u) / dTot;
					if (u > 1000u) u = 1000u;
					cpuUtilPm[c] = u;
				}
			}
			histBusy[oldIdx][c] = busy;
			histTot[oldIdx][c] = tot;
		}
		ringIdx = (ringIdx + 1u) % kRingLen;
		if (ringIdx == 0u) ringWarm = true;

		uint32_t sumBusyPm = 0u;
		for (unsigned int c = 0u; c < ncpu; ++c) {
			sumBusyPm += cpuUtilPm[c];
		}
		uint32_t domUtilPm[3] = {0u, 0u, 0u};
		for (unsigned d = 0; d < 3u; ++d) {
			for (uint32_t k = 0; k < kDomCpuCount[d]; ++k) {
				const uint32_t c = kDomCpuStart[d] + k;
				if (c < 8u && cpuUtilPm[c] > domUtilPm[d]) domUtilPm[d] = cpuUtilPm[c];
			}
			if (d > 0u) {
				quietNs[d] = (domUtilPm[d] < 300u) ? (quietNs[d] + dtNs) : 0ULL;
			}
		}
		const bool displayOn = __atomic_load_n(&gDisplayPowered, __ATOMIC_ACQUIRE) != 0u;
		const bool heavyFraming = displayOn && (nuwa_cpufreq_heavy_framing(
		    gpuFloor ? 1 : 0, touchBoost ? 1 : 0, domUtilPm[1], domUtilPm[2], sumBusyPm) != 0);
		const bool frameIdle250ms = !displayOn || ((nowNs >= lastFlipNs) &&
		                            ((nowNs - lastFlipNs) >= 250ULL * 1000000ULL));
		const bool videoActive = (lastVpuOutNs != 0ULL) && (nowNs >= lastVpuOutNs) &&
		                         ((nowNs - lastVpuOutNs) < 1000ULL * 1000000ULL);
		bool fastDropIdle = !displayOn;
		if (idleSave && uiReady && !bootBoost &&
		    nuwa_cpufreq_quiet_idle(displayOn ? 1 : 0, touchBoost ? 1 : 0,
		                            heavyFraming ? 1 : 0, frameIdle250ms ? 1 : 0,
		                            videoActive ? 1 : 0) != 0) {
			quietTicks = 16u;
			quietIdle = true;
			fastDropIdle = true;
		} else {
			quietTicks = 0u;
			quietIdle = false;
			fastDropIdle = !displayOn;
		}
		const uint32_t downStreakLimit = quietIdle ? 1u : 6u;

		uint32_t maxRatioPm = 0u;
		for (unsigned d = 0; d < 3u; ++d) {
			if (!gDom[d].enabled) continue;
			const uint32_t maxKhz = gDom[d].khz[gDom[d].rows - 1u];
			uint32_t needKhz = 0u;
			if (bootBoost) {
				needKhz = maxKhz;
			} else {
				needKhz = static_cast<uint32_t>((uint64_t(maxKhz) * domUtilPm[d] * 5u) / 4000u); /* 1.25x headroom on busiest CPU */
				if (fastDropIdle) {
					/* Stage 2: >250ms no-touch & no-heavy-frame bright-screen idle -> immediate lowest OPP */
					needKhz = 0u;
				} else if (quietIdle) {
					/* Wave B1 bright-screen idle floor: Gold (d1) -> 499 MHz, Prime (d2) -> 595 MHz */
					if (d == 1u && needKhz > 499200u) needKhz = 499200u;
					if (d == 2u && needKhz > 595200u) needKhz = 595200u;
				}
				const uint32_t floorPct = nuwa_cpufreq_domain_floor_pct(
				    d, heavyFraming ? 1 : 0, touchBoost ? 1 : 0, 1, quietNs[d]);
				if (floorPct > 0u) {
					const uint32_t floorKhz = (maxKhz * floorPct) / 100u;
					if (needKhz < floorKhz) needKhz = floorKhz;
				}
			}
			uint32_t domThermCapPct = nuwa_cpufreq_domain_thermal_cap_pct(
			    d, domDeciC[d], pHotDeciC, thermCapPct);
			if (!uiReady && domThermCapPct > 78u) domThermCapPct = 78u;
			const uint32_t thermMaxKhz = (maxKhz * domThermCapPct) / 100u;
			if (needKhz > thermMaxKhz) needKhz = thermMaxKhz;
			const uint32_t want = pickLevelAtOrAbove(gDom[d], needKhz);
			if (want > gDom[d].cur) {
				writeLevel(gDom[d], want, false);
				gDom[d].lowStreak = 0u;
			} else if (fastDropIdle && want < gDom[d].cur) {
				writeLevel(gDom[d], want, false);
				gDom[d].lowStreak = 0u;
			} else if (domThermCapPct < 100u && want < gDom[d].cur) {
				writeLevel(gDom[d], want, false);
				gDom[d].lowStreak = 0u;
			} else if (!bootBoost && gDom[d].cur > 0u &&
			           (quietIdle ? (want < gDom[d].cur)
			                      : (needKhz <= (gDom[d].khz[gDom[d].cur - 1u] * 85u) / 100u))) {
				if (++gDom[d].lowStreak >= downStreakLimit) {
					writeLevel(gDom[d], gDom[d].cur - 1u, false);
					gDom[d].lowStreak = 0u;
				}
			} else {
				gDom[d].lowStreak = 0u;
			}
			const uint32_t ratioPm = (gDom[d].khz[gDom[d].cur] * 1000u) / maxKhz;
			if (ratioPm > maxRatioPm) maxRatioPm = ratioPm;
		}
		if (gL3.enabled) {
			uint32_t l3RatioPm = maxRatioPm;
			const uint32_t l3Tier = nuwa_cpufreq_l3_tier(
			    1, heavyFraming ? 1 : 0, touchBoost ? 1 : 0,
			    domUtilPm[0], domUtilPm[1], domUtilPm[2], sumBusyPm);
			const uint32_t tierRatioPm = (l3Tier >= 2u) ? 1000u : (l3Tier == 1u ? 500u : 0u);
			if (bootBoost) {
				l3RatioPm = 1000u;
			} else if (quietIdle) {
				l3RatioPm = 0u;
			} else if (l3RatioPm < tierRatioPm) {
				l3RatioPm = tierRatioPm;
			}
			if (l3RatioPm > thermCapPct * 10u) l3RatioPm = thermCapPct * 10u;
			const uint32_t l3Need = (gL3.khz[gL3.rows - 1u] * l3RatioPm) / 1000u;
			const uint32_t l3Want = pickLevelAtOrAbove(gL3, l3Need);
			if (l3Want > gL3.cur) {
				writeLevel(gL3, l3Want, true);
				gL3.lowStreak = 0u;
			} else if (fastDropIdle && l3Want < gL3.cur) {
				writeLevel(gL3, l3Want, true);
				gL3.lowStreak = 0u;
			} else if (thermCapPct < 100u && l3Want < gL3.cur) {
				writeLevel(gL3, l3Want, true);
				gL3.lowStreak = 0u;
			} else if (!bootBoost && gL3.cur > 0u && l3Want < gL3.cur) {
				if (++gL3.lowStreak >= downStreakLimit) {
					writeLevel(gL3, gL3.cur - 1u, true);
					gL3.lowStreak = 0u;
				}
			} else {
				gL3.lowStreak = 0u;
			}
		}
	}
}

}  // namespace

extern "C" void nuwa_cpufreq_display_power(bool on) {
	__atomic_store_n(&gDisplayPowered, on ? 1u : 0u, __ATOMIC_RELEASE);
}

extern "C" void nuwa_cpufreq_set_step(const char *msg) {
	snprintf(native_cpufreq_row, sizeof(native_cpufreq_row), "%s", msg ? msg : "");
	native_cpufreq_stage = 2u;
}

extern "C" void nuwa_stage1_usb_dpu_probe(void) {
	/* 100% read-only Stage 1 hardware probe touching ONLY always-on fabrics already
	 * proven safe on nuwa: GCC (0x00139000), SPMI core (0x0c400000), apps-smmu (0x15000000).
	 * Never touch USB DWC3 (0x0a600000), DISPCC (0x0af08000), or MDP (0x0ae01000) here,
	 * as gated/XPU-protected peripheral windows can trigger an immediate t=3s SError reset. */
	uint32_t usbGdsc = 0, usbCbcr = 0x80000000u, usbAxiCbcr = 0x80000000u;
	if (IODeviceMemory *m = IODeviceMemory::withRange(0x00139000ULL, 0x1000u)) {
		if (IOMemoryMap *mp = m->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(mp->getVirtualAddress());
			if (b && mp->getLength() >= 0x1000u) {
				usbGdsc = rd32(b, 0x004u);    /* GCC_USB30_PRIM_GDSCR (0x39004): bit 31 PWR_ON */
				usbCbcr = rd32(b, 0x018u);    /* GCC_USB30_PRIM_MASTER_CBCR (0x39018): bit 31 CLK_OFF */
				usbAxiCbcr = rd32(b, 0x088u); /* GCC_CFG_NOC_USB3_PRIM_AXI_CBCR (0x39088): bit 31 CLK_OFF */
			}
			mp->release();
		}
		m->release();
	}
	const uint32_t usbClkBits = (((usbGdsc >> 31) & 1u) << 2) |
	                            ((((usbCbcr >> 31) & 1u) == 0u ? 1u : 0u) << 1) |
	                            (((usbAxiCbcr >> 31) & 1u) == 0u ? 1u : 0u);

	int32_t sdamApid = -1;
	if (IODeviceMemory *m = IODeviceMemory::withRange(0x0c400000ULL, 0x3000u)) {
		if (IOMemoryMap *mp = m->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(mp->getVirtualAddress());
			if (b && mp->getLength() >= 0x3000u) {
				for (uint32_t i = 0; i < 1024u; ++i) {
					const uint32_t v = rd32(b, 0x2000u + i * 4u);
					if (((v >> 8) & 0xfffu) == 0x071u) {
						sdamApid = static_cast<int32_t>(i);
						break;
					}
				}
			}
			mp->release();
		}
		m->release();
	}

	int32_t smrUsb = -1, smrDpu = -1;
	if (IODeviceMemory *m = IODeviceMemory::withRange(0x15000000ULL, 0x2000u)) {
		if (IOMemoryMap *mp = m->map(kIOMapAnywhere | kIOMapInhibitCache)) {
			volatile uint8_t *b = reinterpret_cast<volatile uint8_t *>(mp->getVirtualAddress());
			if (b && mp->getLength() >= 0x2000u) {
				for (uint32_t i = 0; i < 128u; ++i) {
					const uint32_t smr = rd32(b, 0x800u + i * 4u);
					if ((smr & 0x80000000u) == 0u) continue;
					const uint32_t sid = smr & 0x7fffu;
					if (sid == 0x0040u && smrUsb < 0) smrUsb = static_cast<int32_t>(i);
					if ((sid == 0x1c00u || sid == 0x1c02u) && smrDpu < 0) smrDpu = static_cast<int32_t>(i);
				}
			}
			mp->release();
		}
		m->release();
	}

	snprintf(gStage1Tag, sizeof(gStage1Tag), "U:c%u/%d/%d D:smr%d",
	         usbClkBits, smrUsb, sdamApid, smrDpu);
	IOLog("nuwa-stage1: usb clk=%u(g=%08x c=%08x a=%08x) smr40=%d sdam071=%d | dpu smr1c=%d\n",
	      usbClkBits, usbGdsc, usbCbcr, usbAxiCbcr, smrUsb, sdamApid, smrDpu);
}

extern "C" void nuwa_cpufreq_install(void) {
	if (gStarted) return;
	gStarted = true;

	unsigned mode = 4u;
	(void)PE_parse_boot_argn("nuwa-cpufreq", &mode, sizeof(mode));
	gCpuMode = mode;
	if (gCpuMode == 0u) {
		native_cpufreq_stage = 0u;
		return;
	}
	unsigned capMhz = 0u, boostMs = 200u, bootBoostMs = 70000u, turbo = 0u;
	if (PE_parse_boot_argn("nuwa-cpufreq-cap", &capMhz, sizeof(capMhz)) && capMhz >= 300u) {
		gCapKhz = capMhz * 1000u;
	}
	(void)PE_parse_boot_argn("nuwa-cpufreq-boost-ms", &boostMs, sizeof(boostMs));
	gBoostMs = boostMs;
	(void)PE_parse_boot_argn("nuwa-cpufreq-boot-ms", &bootBoostMs, sizeof(bootBoostMs));
	gBootBoostMs = bootBoostMs;
	(void)PE_parse_boot_argn("nuwa-cpufreq-turbo", &turbo, sizeof(turbo));
	gTurbo = (turbo != 0u);

	native_cpufreq_stage = 1u;
	unsigned ok = 0u;
	for (unsigned d = 0; d < 3u; ++d) {
		if (initEpssDom(gDom[d], kEpssDomPhys[d], kEpssDomCpus[d], false)) ++ok;
	}
	(void)initEpssDom(gL3, kEpssL3Phys, 0u, true);
	if (ok == 0u) {
		native_cpufreq_stage = 0xdead0001u;
		updateBannerRow();
		return;
	}

	if (gCpuMode == 2u && gDom[0].enabled) {
		writeLevel(gDom[0], gDom[0].rows - 1u, false);
		native_cpufreq_stage = 2u;
	} else if (gCpuMode == 3u) {
		for (unsigned d = 0; d < 3u; ++d) {
			if (gDom[d].enabled) writeLevel(gDom[d], gDom[d].rows - 1u, false);
		}
		if (gL3.enabled) writeLevel(gL3, gL3.rows - 1u, true);
		native_cpufreq_stage = 3u;
	} else if (gCpuMode >= 4u) {
		if (gBootBoostMs > 0u) {
			for (unsigned d = 0; d < 3u; ++d) {
				if (gDom[d].enabled) writeLevel(gDom[d], gDom[d].rows - 1u, false);
			}
			if (gL3.enabled) writeLevel(gL3, gL3.rows - 1u, true);
			__atomic_store_n(&gBootBoostActive, 1u, __ATOMIC_RELAXED);
		}
		thread_t th = nullptr;
		if (kernel_thread_start(cpuFreqThread, nullptr, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
			native_cpufreq_stage = 4u;
		}
	}
	updateBannerRow();
}

extern "C" void sheng_cpufreq_poll(void) {
	if (gStarted) {
		updateBannerRow();
	}
}

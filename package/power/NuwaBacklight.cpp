// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8550 MIPI DSI0 AMOLED panel brightness for nuwa (Xiaomi 13 Pro, Samsung m2_38_0c_0a_dsc_cmd),
// adapted from UniXNU fuxi AppleARMBacklight.cpp (DSI0 TPG command-DMA FIFO DCS 0x51).
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <kern/clock.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSNumber.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include "NuwaPanelCore.h"

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern volatile uint32_t native_legacy_swapstat[16];
extern volatile uint32_t native_legacy_panel_off __attribute__((weak_import));
int armcpu_spi_attach(uint32_t intid, bool edge, void (*fn)(void *), void *ctx, uint32_t *outCpu, uint64_t *outAffinity) __attribute__((weak_import));
int armcpu_spi_mask(uint32_t intid, bool masked) __attribute__((weak_import));
void nuwa_backlight_static_init(void) __asm__("__GLOBAL__sub_I_NuwaBacklight.cpp");
void nuwa_backlight_install(void);
void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc);
void nuwa_panel_get_stats(uint32_t *mode, uint32_t *peakHz, uint32_t *switches,
                          uint32_t *teBeforeUs, uint32_t *teAfterUs,
                          uint32_t *vsyncBase, uint32_t *vsyncCur,
                          uint32_t *lastDbv, int32_t *lastRc);
uint32_t nuwa_panel_measure_te_us(void);
unsigned native_legacy_refresh_hz(void);
void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs, uint32_t *spurious, uint32_t *faulted);
void nuwa_backlight_force(uint32_t level);
bool nuwa_backlight_in_sleep_guard(void);
void sheng_display_standby_notify(bool off);
void nuwa_cpufreq_display_power(bool on) __attribute__((weak_import));
void nuwa_sleep_on_display_power(bool on) __attribute__((weak_import));
void nuwa_touch_on_display_wake(void) __attribute__((weak_import));
void sheng_display_standby_wait_awake(void);
int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx);
void sheng_dpu_vblank_arm(bool enable);
uint64_t sheng_dpu_vblank_last_abs(void);
}

namespace {

constexpr uint64_t kDsi0Base = 0x0ae94000ULL;
constexpr uint64_t kDsi0Size = 0x1000ULL;
constexpr uint32_t kDsiCtrl = 0x04u;
constexpr uint32_t kDsiStatus = 0x08u;
constexpr uint32_t kDsiDmaCtrl = 0x3cu;
constexpr uint32_t kDsiDmaLen = 0x4cu;
constexpr uint32_t kDsiDmaTrigger = 0x90u;
constexpr uint32_t kDsiIntCtrl = 0x110u;
constexpr uint32_t kDsiTpgCtrl = 0x15cu;
constexpr uint32_t kDsiTpgFifo = 0x17cu;
constexpr uint32_t kDsiTpgFifoReset = 0x1ecu;
constexpr uint32_t kDsiDmaSchedule = 0x390u;
constexpr uint32_t kDsiIntStatusBits = 0x55115501u;
constexpr uint32_t kDsiIntError = 1u << 24;
constexpr uint32_t kDsiIntDmaDone = 1u << 0;

constexpr uint32_t kMaxLevel = 2047u;   // mi,mdss-dsi-fac-bl-max-level = 0x7ff
constexpr uint32_t kMinLevel = 200u;    // indoor-visible minimum DBV on Samsung E6 OLED (between 170 too dark & 220 too bright)
constexpr uint32_t kBootDimLevel = 320u;  // pre-UI (!uiReady) low-power boot DBV (320/1024 scale)
constexpr uint32_t kBootMinLevel = 320u;  // pre-UI boot floor until UI flips > 3
constexpr uint32_t kInitLevel = 1024u;  // 50% initial level
constexpr uint32_t kBootDimUi = 435u;   // uiToDbv(435) = 300 + ((50 * 51) >> 7) = 319 DBV
constexpr uint32_t kStepMs = 16u;

// 17-point CIE 1976 L* perceptual OLED LUT starting at 200 DBV (balanced dim minimum),
// ramping smoothly to 2047 DBV without bottom-end jumpiness.
uint32_t uiToDbv(uint32_t ui) {
	static constexpr uint16_t kLut[17] = {
		200, 226, 260, 300, 350, 410, 478, 558,
		650, 756, 878, 1016, 1172, 1348, 1548, 1776, 2047
	};
	if (ui >= kMaxLevel) return kMaxLevel;
	const uint32_t idx = ui >> 7;
	const uint32_t frac = ui & 127u;
	const uint32_t a = kLut[idx];
	const uint32_t b = kLut[idx + 1u];
	return a + (((b - a) * frac) >> 7);
}

// SM8550 MDSS / DPU 9.0 CMD-mode INTF_1 TEAR RD_PTR VBlank IRQ (mainline Linux dpu_hw_interrupts.c + dpu_9_0_sm8550.h):
//   GIC_SPI 83 (INTID 115) -> MDSS_HW_INTR_STATUS (0x0ae00010, bit 0 = MDP)
//   MDP_INTF_REV_7xxx_TEAR_OFF(1) = 0x35800 w.r.t. MDP base 0x0ae01000 -> phys 0x0ae36800
//   EN=+0x800, STATUS=+0x804, CLEAR=+0x808 inside page 0x0ae36000; intr_tear_rd_ptr = BIT(2).
constexpr uint64_t kMdssBase = 0x0ae00000ULL;
constexpr uint64_t kMdssSize = 0x2000ULL; /* 0x0ae00000 MDSS + 0x0ae01000 MDP top INTR regs */
constexpr uint32_t kMdssHwIntrStatus = 0x010u;
constexpr uint32_t kMdssIntrMdpBit = (1u << 0);
constexpr uint32_t kMdpIntrEnOff = 0x1010u;
constexpr uint32_t kMdpIntrClearOff = 0x1018u;
constexpr uint64_t kIntf1PageBase = 0x0ae36000ULL;
constexpr uint64_t kIntf1PageSize = 0x1000ULL;
constexpr uint32_t kIntf1TearIntrEn = 0x800u;
constexpr uint32_t kIntf1TearIntrStatus = 0x804u;
constexpr uint32_t kIntf1TearIntrClear = 0x808u;
constexpr uint32_t kIntf1TearRdPtrBit = (1u << 2);
constexpr uint32_t kMdssGicIntid = 32u + 83u;

IOMemoryMap *gMdssMap = nullptr;
volatile uint32_t *gMdssVa = nullptr;
IOMemoryMap *gIntf1Map = nullptr;
volatile uint32_t *gIntf1Va = nullptr;
volatile uint32_t gVblankInitTried = 0;
volatile uint32_t gVblankEnabled = 0;
volatile uint32_t gVblankWanted = 0;
volatile uint32_t gVblankSuspended = 0;
volatile uint32_t gVblankFaulted = 0;
volatile uint32_t gVblankSpurious = 0;
volatile uint64_t gVblankIrqs = 0;
volatile uint64_t gLastVblankAbs = 0;
void (*volatile gVblankCb)(void *) = nullptr;
void *volatile gVblankCtx = nullptr;

static inline uint32_t rdOff(volatile uint32_t *base, uint32_t reg) {
	uint32_t v = base[reg / 4u];
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wrOff(volatile uint32_t *base, uint32_t reg, uint32_t value) {
	__asm__ volatile("dsb sy" ::: "memory");
	base[reg / 4u] = value;
	__asm__ volatile("dsb sy" ::: "memory");
}

static void vblankApplyHw(bool enable) {
	if (!__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE) || !gIntf1Va) return;
	if (__atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) != 0u) return;
	const uint32_t cur = rdOff(gIntf1Va, kIntf1TearIntrEn);
	if (enable) {
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrEn, cur | kIntf1TearRdPtrBit);
	} else {
		wrOff(gIntf1Va, kIntf1TearIntrEn, cur & ~kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
	}
}

static void vblankTripFault(void) {
	__atomic_store_n(&gVblankFaulted, 1u, __ATOMIC_RELEASE);
	if (gIntf1Va) {
		wrOff(gIntf1Va, kIntf1TearIntrEn, rdOff(gIntf1Va, kIntf1TearIntrEn) & ~kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
	}
	if (&armcpu_spi_mask) {
		(void)armcpu_spi_mask(kMdssGicIntid, true);
	}
}

static void nuwaMdssVblankIrq(void *) {
	if (!gMdssVa || !gIntf1Va) return;
	if (__atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) != 0u ||
	    __atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) != 0u) {
		wrOff(gIntf1Va, kIntf1TearIntrEn, rdOff(gIntf1Va, kIntf1TearIntrEn) & ~kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
		if (__atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) != 0u && &armcpu_spi_mask) {
			(void)armcpu_spi_mask(kMdssGicIntid, true);
		}
		return;
	}
	const uint32_t mdssSt = rdOff(gMdssVa, kMdssHwIntrStatus);
	if ((mdssSt & kMdssIntrMdpBit) == 0u) {
		if (__atomic_fetch_add(&gVblankSpurious, 1u, __ATOMIC_RELAXED) > 256u) {
			vblankTripFault();
		}
		return;
	}
	const uint32_t tearSt = rdOff(gIntf1Va, kIntf1TearIntrStatus);
	if ((tearSt & kIntf1TearRdPtrBit) != 0u) {
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
		__atomic_store_n(&gLastVblankAbs, mach_absolute_time(), __ATOMIC_RELEASE);
		__atomic_fetch_add(&gVblankIrqs, 1ull, __ATOMIC_RELAXED);
		void (*cb)(void *) = __atomic_load_n(&gVblankCb, __ATOMIC_ACQUIRE);
		void *ctx = __atomic_load_n(&gVblankCtx, __ATOMIC_ACQUIRE);
		if (cb) cb(ctx);
	} else if (__atomic_fetch_add(&gVblankSpurious, 1u, __ATOMIC_RELAXED) > 256u) {
		vblankTripFault();
	}
}

static void ensureVblankInit(void) {
	uint32_t expected = 0u;
	if (!__atomic_compare_exchange_n(&gVblankInitTried, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		while (__atomic_load_n(&gVblankInitTried, __ATOMIC_ACQUIRE) == 1u) {
			IOSleep(1);
		}
		return;
	}
	unsigned hwVb = 1u;
	(void)PE_parse_boot_argn("gop-hw-vblank", &hwVb, sizeof(hwVb));
	if (!hwVb || !&armcpu_spi_attach) {
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	IODeviceMemory *mMdss = IODeviceMemory::withRange(kMdssBase, kMdssSize);
	IOMemoryMap *pMdss = mMdss ? mMdss->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mMdss) mMdss->release();
	IODeviceMemory *mIntf = IODeviceMemory::withRange(kIntf1PageBase, kIntf1PageSize);
	IOMemoryMap *pIntf = mIntf ? mIntf->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mIntf) mIntf->release();
	if (!pMdss || !pIntf || pMdss->getLength() < kMdssSize || pIntf->getLength() < kIntf1PageSize ||
	    !pMdss->getVirtualAddress() || !pIntf->getVirtualAddress()) {
		if (pMdss) pMdss->release();
		if (pIntf) pIntf->release();
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	gMdssMap = pMdss;
	gMdssVa = reinterpret_cast<volatile uint32_t *>(pMdss->getVirtualAddress());
	gIntf1Map = pIntf;
	gIntf1Va = reinterpret_cast<volatile uint32_t *>(pIntf->getVirtualAddress());
	/* Quiesce any UEFI-left MDP top-level or INTF_1_TEAR interrupt bits before unmasking shared GIC SPI 115. */
	wrOff(gMdssVa, kMdpIntrEnOff, 0u);
	wrOff(gMdssVa, kMdpIntrClearOff, 0xFFFFFFFFu);
	wrOff(gIntf1Va, kIntf1TearIntrEn, 0u);
	wrOff(gIntf1Va, kIntf1TearIntrClear, 0xFFFFFFFFu);
	const uint32_t preSt = rdOff(gMdssVa, kMdssHwIntrStatus);
	if ((preSt & ~kMdssIntrMdpBit) != 0u) {
		IOLog("nuwa-vblank: non-MDP MDSS IRQ pending (0x%x), skipping SPI %u attach\n", preSt, kMdssGicIntid);
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	if (armcpu_spi_attach(kMdssGicIntid, false, nuwaMdssVblankIrq, nullptr, nullptr, nullptr) == 0) {
		__atomic_store_n(&gVblankEnabled, 1u, __ATOMIC_RELEASE);
		IOLog("nuwa-vblank: attached GIC SPI %u (DPU 9.0 INTF_1_TEAR RD_PTR)\n", kMdssGicIntid);
	}
	__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
}

IOMemoryMap *gDsiMap = nullptr;
volatile uint32_t *gDsiVa = nullptr;
volatile uint64_t gRequest = 0;
volatile uint32_t gLastReq = kInitLevel;
volatile uint32_t gLastWr = kInitLevel;
volatile int32_t gHz120Rc = -1;
volatile uint32_t gDsiHalt = 0;
bool gMetaRegistered = false;
bool gDsiSleepEnabled = true;
IOLock *gDsiLock = nullptr;
volatile uint32_t gPanelSleeping = 0;
volatile uint64_t gSleepEnterNs = 0ULL;
volatile int32_t gLastWrittenDbv = -1;

static inline uint32_t rd(uint32_t reg) {
	uint32_t v = gDsiVa[reg / 4u];
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

static inline void wr(uint32_t reg, uint32_t value) {
	__asm__ volatile("dsb sy" ::: "memory");
	gDsiVa[reg / 4u] = value;
	__asm__ volatile("dsb sy" ::: "memory");
}

static int dsiSendWords(const uint32_t *words, unsigned count) {
	if (!gDsiVa || !words || count == 0u || count > 8u) return 7;
	if ((rd(kDsiCtrl) & 5u) != 5u) return 1;      // controller enabled + command mode
	if (rd(kDsiStatus) & 2u) return 2;            // command DMA busy
	if (rd(kDsiTpgCtrl)) return 3;                // TPG FIFO busy
	if (rd(kDsiIntCtrl) & kDsiIntError) return 4; // pending DSI error

	const uint32_t dma = rd(kDsiDmaCtrl);
	const uint32_t schedule = rd(kDsiDmaSchedule);
	const uint32_t length = rd(kDsiDmaLen);

	wr(kDsiIntCtrl, (rd(kDsiIntCtrl) & ~kDsiIntStatusBits) | kDsiIntDmaDone);
	wr(kDsiTpgCtrl, 0x30006u);
	for (unsigned i = 0; i < count; ++i) {
		wr(kDsiTpgFifo, words[i]);
	}
	if (count & 1u) {
		wr(kDsiTpgFifo, 0u);  // SM8550 DSI0 TPG FIFO is 64-bit wide; pad odd 32-bit word count
	}
	wr(kDsiDmaCtrl, (dma & 0x2bffffffu) | 0x10000000u);
	wr(kDsiDmaSchedule, schedule & ~2u);
	wr(kDsiDmaLen, count * 4u);
	wr(kDsiDmaTrigger, 1u);

	int rc = 6;
	uint32_t status = 0;
	for (unsigned n = 0; n < 5000u; ++n) {
		status = rd(kDsiIntCtrl);
		if (status & kDsiIntError) { rc = 5; break; }
		if (status & kDsiIntDmaDone) { rc = 0; break; }
		IODelay(10);
	}

	wr(kDsiIntCtrl, (status & ~kDsiIntStatusBits) | kDsiIntDmaDone);
	wr(kDsiTpgCtrl, 0u);
	wr(kDsiTpgFifoReset, 1u);
	wr(kDsiTpgFifoReset, 0u);
	wr(kDsiDmaCtrl, dma);
	wr(kDsiDmaSchedule, schedule);
	wr(kDsiDmaLen, length);
	return rc;
}

static int dsiSendDcs(uint8_t dt, const uint8_t *bytes, unsigned len) {
	if (!bytes || len == 0u || len > 16u) return 7;
	uint32_t w[5] = {};
	if (dt == 0x05u && len == 1u) {
		w[0] = (0x80u << 24) | (0x05u << 16) | bytes[0];
		return dsiSendWords(w, 1u);
	}
	if (dt == 0x15u && len == 2u) {
		w[0] = (0x80u << 24) | (0x15u << 16) | (static_cast<uint32_t>(bytes[1]) << 8) | bytes[0];
		return dsiSendWords(w, 1u);
	}
	w[0] = (0xc0u << 24) | (static_cast<uint32_t>(dt) << 16) | (len & 0xffffu);
	const unsigned pWords = (len + 3u) / 4u;
	for (unsigned i = 0; i < pWords; ++i) {
		uint32_t v = 0u;
		for (unsigned b = 0; b < 4u; ++b) {
			const unsigned idx = i * 4u + b;
			const uint32_t byteVal = (idx < len) ? bytes[idx] : 0xffu;
			v |= (byteVal << (b * 8u));
		}
		w[1u + i] = v;
	}
	return dsiSendWords(w, 1u + pWords);
}

// DCS 0x51 (set_display_brightness), 12-bit big-endian (qcom,mdss-dsi-bl-inverted-dbv)
static int dsiSetBrightness(uint32_t level) {
	const uint8_t cmd[3] = {
		0x51u,
		static_cast<uint8_t>((level >> 8) & 0xffu),
		static_cast<uint8_t>(level & 0xffu),
	};
	return dsiSendDcs(0x39u, cmd, 3u);
}

static int dsiSendDcsRetry(uint8_t dt, const uint8_t *bytes, unsigned len) {
	int rc = 7;
	for (unsigned attempt = 0; attempt < 10u; ++attempt) {
		rc = dsiSendDcs(dt, bytes, len);
		if (rc != 2 && rc != 3) break; // retry only transient DMA/TPG busy
		IOSleep(2);
	}
	return rc;
}

// Samsung E6 LTPO dynamic 120Hz/60Hz refresh engine (ported from pubglite55-UniXNU-nuwa).
nuwa_panel::PanelRefreshState gPanelState = {};
bool gTeSyncEnabled = true;
volatile uint32_t gPanelMode = 121u;
volatile uint32_t gPanelPeakHz = 60u;
volatile uint32_t gPanelSwitches = 0u;
volatile uint32_t gTeBeforeUs = 0u;
volatile uint32_t gTeAfterUs = 0u;
volatile uint32_t gBaseVsyncCfg = 0u;
volatile uint32_t gCurVsyncCfg = 0u;

static void ensureIntf1Mapped(void) {
	if (gIntf1Va) return;
	ensureVblankInit();
	if (gIntf1Va) return;
	IODeviceMemory *mIntf = IODeviceMemory::withRange(kIntf1PageBase, kIntf1PageSize);
	IOMemoryMap *pIntf = mIntf ? mIntf->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mIntf) mIntf->release();
	if (pIntf) {
		gIntf1Map = pIntf;
		gIntf1Va = reinterpret_cast<volatile uint32_t *>(pIntf->getVirtualAddress());
	}
}

static uint32_t measureTePeriodUsNow(void) {
	if (!gIntf1Va || __atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) return 0u;
	const uint64_t began = mach_absolute_time();
	uint64_t lastWrap = 0;
	uint32_t best = 0;
	uint32_t wraps = 0;
	uint32_t prev = rdOff(gIntf1Va, nuwa_panel::kTearLineCount) & nuwa_panel::kTearLineCountMask;
	for (;;) {
		const uint32_t line = rdOff(gIntf1Va, nuwa_panel::kTearLineCount) & nuwa_panel::kTearLineCountMask;
		const uint64_t now = mach_absolute_time();
		uint64_t ns = 0;
		absolutetime_to_nanoseconds(now - began, &ns);
		if (ns > 100000000ULL) break;
		if (prev > 16u && line < (prev / 2u)) {
			if (lastWrap != 0ULL) {
				uint64_t gap = 0;
				absolutetime_to_nanoseconds(now - lastWrap, &gap);
				const uint32_t us = static_cast<uint32_t>(gap / 1000ULL);
				if (us > 1000u && (best == 0u || us < best)) {
					best = us;
				}
				if (++wraps >= 3u) break;
			}
			lastWrap = now;
		}
		prev = line;
		IODelay(10);
	}
	return best;
}

static int dsiSendDcsCmdRetry(const nuwa_panel::DcsCmd &cmd) {
	uint32_t words[5] = {};
	const size_t wc = nuwa_panel::packDcsWords(cmd, words);
	if (wc == 0u) return 7;
	int rc = 7;
	for (unsigned attempt = 0; attempt < 10u; ++attempt) {
		rc = dsiSendWords(words, static_cast<unsigned>(wc));
		if (rc != 2 && rc != 3) break;
		IOSleep(2);
	}
	return rc;
}

static int dsiSendSeqLocked(const nuwa_panel::DcsCmd *cmds, size_t count) {
	for (size_t i = 0; i < count; ++i) {
		const int rc = dsiSendDcsCmdRetry(cmds[i]);
		if (rc != 0) {
			return static_cast<int>(i * 10u + static_cast<unsigned>(rc));
		}
	}
	return 0;
}

static void panelOnSleepLocked(void) {
	gPanelState.onSleep();
	__atomic_store_n(&gPanelPeakHz, 60u, __ATOMIC_RELEASE);
	const uint32_t baseCfg = __atomic_load_n(&gBaseVsyncCfg, __ATOMIC_ACQUIRE);
	if (gTeSyncEnabled && gIntf1Va && baseCfg != 0u) {
		wrOff(gIntf1Va, nuwa_panel::kTearSyncCfgVsync, baseCfg);
		__atomic_store_n(&gCurVsyncCfg, baseCfg, __ATOMIC_RELEASE);
	}
}

static int applyPanelRefreshLocked(uint32_t dbv, bool forceReapply) {
	if (__atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE) || !gDsiVa) return -1;
	const nuwa_panel::RefreshDecision d = gPanelState.evaluate(dbv, forceReapply);
	if (d.action == nuwa_panel::RefreshAction::kNone) return 0;

	int rc = 0;
	if (d.sendFixTe) {
		rc = dsiSendSeqLocked(nuwa_panel::kWindowFull,
		                      sizeof(nuwa_panel::kWindowFull) / sizeof(nuwa_panel::kWindowFull[0]));
		if (rc == 0) {
			rc = dsiSendSeqLocked(nuwa_panel::kFixTe120,
			                      sizeof(nuwa_panel::kFixTe120) / sizeof(nuwa_panel::kFixTe120[0]));
		}
		if (rc != 0) {
			__atomic_store_n(&gHz120Rc, rc, __ATOMIC_RELAXED);
			IOLog("nuwa-backlight: FIX TE 120Hz failed rc=%d\n", rc);
			return rc;
		}
	}
	if (d.action == nuwa_panel::RefreshAction::kEnter120Auto) {
		rc = dsiSendSeqLocked(nuwa_panel::kAuto120,
		                      sizeof(nuwa_panel::kAuto120) / sizeof(nuwa_panel::kAuto120[0]));
	} else if (d.action == nuwa_panel::RefreshAction::kEnter120Manual) {
		rc = dsiSendSeqLocked(nuwa_panel::kManual120,
		                      sizeof(nuwa_panel::kManual120) / sizeof(nuwa_panel::kManual120[0]));
	} else {
		rc = dsiSendSeqLocked(nuwa_panel::kManual60,
		                      sizeof(nuwa_panel::kManual60) / sizeof(nuwa_panel::kManual60[0]));
	}
	__atomic_store_n(&gHz120Rc, rc, __ATOMIC_RELAXED);
	if (rc != 0) {
		IOLog("nuwa-backlight: panel refresh switch action=%u failed rc=%d\n",
		      static_cast<unsigned>(d.action), rc);
		return rc;
	}

	const uint32_t baseCfg = __atomic_load_n(&gBaseVsyncCfg, __ATOMIC_ACQUIRE);
	if (gTeSyncEnabled && gIntf1Va && baseCfg != 0u) {
		const uint32_t targetCfg = d.halveVsync ? nuwa_panel::halveVsyncCount(baseCfg) : baseCfg;
		wrOff(gIntf1Va, nuwa_panel::kTearSyncCfgVsync, targetCfg);
		__atomic_store_n(&gCurVsyncCfg, targetCfg, __ATOMIC_RELEASE);
	}

	gPanelState.commit(d);
	__atomic_store_n(&gPanelPeakHz, gPanelState.activePeakHz, __ATOMIC_RELEASE);
	const uint32_t sw = __atomic_add_fetch(&gPanelSwitches, 1u, __ATOMIC_RELAXED);
	const uint32_t teNow = measureTePeriodUsNow();
	if (teNow != 0u) {
		__atomic_store_n(&gTeAfterUs, teNow, __ATOMIC_RELEASE);
	}
	IOLog("nuwa-backlight: panel mode=%u peak=%uHz dbv=%u sw=%u te=%uus vsync=%08x->%08x\n",
	      gPanelState.mode, gPanelState.activePeakHz, dbv, sw, teNow,
	      baseCfg, __atomic_load_n(&gCurVsyncCfg, __ATOMIC_RELAXED));
	return 0;
}

// True Samsung E6 AMOLED standby: DCS 0x28 (Display OFF) + 0x10 (Sleep IN)
// Prevents OLED burn-in and cuts panel + DPU VBlank power while screen is off.
static int dsiEnterSleepLocked() {
	if (__atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE) || !gDsiVa) return -1;
	if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) return 0;
	(void)dsiSetBrightness(0u);
	IOSleep(10);
	const uint8_t cmdOff = 0x28u;
	const uint8_t cmdSlp = 0x10u;
	int rc = dsiSendDcsRetry(0x05u, &cmdOff, 1u);
	if (rc != 0) {
		IOLog("nuwa-backlight: DSI 0x28 failed rc=%d\n", rc);
		return rc;
	}
	IOSleep(20);
	rc = dsiSendDcsRetry(0x05u, &cmdSlp, 1u);
	if (rc != 0) {
		IOLog("nuwa-backlight: DSI 0x10 failed rc=%d\n", rc);
		return rc;
	}
	IOSleep(120);
	__atomic_store_n(&gVblankSuspended, 1u, __ATOMIC_RELEASE);
	vblankApplyHw(false);
	uint64_t sleepNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &sleepNs);
	__atomic_store_n(&gSleepEnterNs, sleepNs, __ATOMIC_RELEASE);
	__atomic_store_n(&gPanelSleeping, 1u, __ATOMIC_RELEASE);
	if (&native_legacy_panel_off != nullptr) {
		__atomic_store_n(&native_legacy_panel_off, 1u, __ATOMIC_RELEASE);
	}
	__atomic_store_n(&gLastWrittenDbv, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&gLastWr, 0u, __ATOMIC_RELEASE);
	panelOnSleepLocked();
	IOLog("nuwa-backlight: DSI 0x28+0x10 standby enter rc=0\n");
	return 0;
}

static int dsiExitSleepLocked() {
	if (__atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE) || !gDsiVa) return -1;
	if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) == 0u) return 0;
	const uint8_t cmdOut = 0x11u;
	const uint8_t cmdOn  = 0x29u;
	int rc = dsiSendDcsRetry(0x05u, &cmdOut, 1u);
	if (rc != 0) {
		IOLog("nuwa-backlight: DSI 0x11 failed rc=%d\n", rc);
		return rc;
	}
	IOSleep(120);
	rc = dsiSendDcsRetry(0x05u, &cmdOn, 1u);
	if (rc != 0) {
		IOLog("nuwa-backlight: DSI 0x29 failed rc=%d\n", rc);
		return rc;
	}
	IOSleep(20);
	__atomic_store_n(&gPanelSleeping, 0u, __ATOMIC_RELEASE);
	if (&native_legacy_panel_off != nullptr) {
		__atomic_store_n(&native_legacy_panel_off, 0u, __ATOMIC_RELEASE);
	}
	__atomic_store_n(&gSleepEnterNs, 0ULL, __ATOMIC_RELEASE);
	const uint32_t req = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
	const uint32_t mapped = uiToDbv(req > 0u ? req : kInitLevel);
	const uint32_t wakeDbv = mapped > kMaxLevel ? kMaxLevel : (mapped < kMinLevel ? kMinLevel : mapped);
	(void)applyPanelRefreshLocked(wakeDbv, true);
	__atomic_store_n(&gVblankSuspended, 0u, __ATOMIC_RELEASE);
	if (__atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u) {
		vblankApplyHw(true);
	}
	__atomic_store_n(&gLastWrittenDbv, -1, __ATOMIC_RELEASE);
	if (&nuwa_cpufreq_display_power != nullptr) nuwa_cpufreq_display_power(true);
	if (&nuwa_sleep_on_display_power != nullptr) nuwa_sleep_on_display_power(true);
	if (&nuwa_touch_on_display_wake != nullptr) nuwa_touch_on_display_wake();
	IOLog("nuwa-backlight: DSI 0x11+0x29 standby exit rc=0\n");
	return 0;
}

}  // namespace

class NuwaBacklight : public IOService {
	OSDeclareDefaultStructors(NuwaBacklight)

	IOWorkLoop *loop_ = nullptr;
	IOTimerEventSource *fade_ = nullptr;
	IOTimerEventSource *request_ = nullptr;
	IOTimerEventSource *bootRestore_ = nullptr;
	IOTimerEventSource *sleepPower_ = nullptr;
	static constexpr uint32_t kSleepPowerDelayMs = 1500u;
	uint32_t level_ = kInitLevel;
	uint32_t from_ = kInitLevel;
	uint32_t to_ = kInitLevel;
	int32_t written_ = -1;
	uint64_t start_ = 0;
	uint64_t period_ = 0;
	bool published_ = false;
	bool bootDimmed_ = false;

	static inline const OSMetaClass *gAppleClass = nullptr;

	static uint64_t now() { return mach_absolute_time(); }

	void writeHw(uint32_t goal) {
		if (__atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE) || !published_) return;
		if (gDsiLock) IOLockLock(gDsiLock);
		if (goal == 0u && gDsiSleepEnabled) {
			(void)dsiEnterSleepLocked();
			if (gDsiLock) IOLockUnlock(gDsiLock);
			return;
		}
		if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) {
			if (dsiExitSleepLocked() != 0) {
				if (gDsiLock) IOLockUnlock(gDsiLock);
				return;
			}
		}
		const uint32_t flips = __atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED);
		const uint32_t floorLvl = (flips > 3u) ? kMinLevel : kBootMinLevel;
		const uint32_t mapped = uiToDbv(goal);
		const uint32_t clamped =
		    mapped > kMaxLevel ? kMaxLevel : (mapped < floorLvl ? floorLvl : mapped);
		if (__atomic_load_n(&gLastWrittenDbv, __ATOMIC_ACQUIRE) != static_cast<int32_t>(clamped)) {
			const int rc = dsiSetBrightness(clamped);
			if (rc == 0) {
				__atomic_store_n(&gLastWrittenDbv, static_cast<int32_t>(clamped), __ATOMIC_RELEASE);
				__atomic_store_n(&gLastWr, clamped, __ATOMIC_RELAXED);
			} else if (rc >= 5) {
				__atomic_store_n(&gLastWrittenDbv, static_cast<int32_t>(clamped), __ATOMIC_RELEASE);
				__atomic_store_n(&gDsiHalt, 1u, __ATOMIC_RELEASE);
				IOLog("nuwa-backlight: DSI write halt lvl=%u rc=%d\n", clamped, rc);
			}
		}
		if (!__atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE)) {
			(void)applyPanelRefreshLocked(clamped, false);
		}
		if (gDsiLock) IOLockUnlock(gDsiLock);
	}

	static void fadeStep(OSObject *owner, IOTimerEventSource *sender) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self) return;
		const uint64_t elapsed = now() - self->start_;
		uint32_t next = self->to_;
		if (elapsed < self->period_) {
			next = static_cast<uint32_t>(
			    static_cast<int64_t>(self->from_) +
			    (static_cast<int64_t>(self->to_) - static_cast<int64_t>(self->from_)) *
			        static_cast<int64_t>(elapsed) / static_cast<int64_t>(self->period_));
		}
		const bool wakeNeeded = (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) && (next > 0u);
		if (next != self->level_ || wakeNeeded) {
			self->writeHw(next);
			self->level_ = next;
		}
		if (next != self->to_) {
			sender->setTimeoutMS(kStepMs);
		}
	}

	static void sleepPowerFired(OSObject *, IOTimerEventSource *) {
		if (gDsiLock) IOLockLock(gDsiLock);
		const bool stillAsleep = (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u);
		if (stillAsleep) {
			if (&nuwa_cpufreq_display_power != nullptr) nuwa_cpufreq_display_power(false);
			if (&nuwa_sleep_on_display_power != nullptr) nuwa_sleep_on_display_power(false);
		}
		if (gDsiLock) IOLockUnlock(gDsiLock);
	}

	void beginFade(uint32_t goal, uint32_t ms) {
		if (sleepPower_) {
			if (goal == 0u) {
				sleepPower_->setTimeoutMS(kSleepPowerDelayMs);
			} else {
				sleepPower_->cancelTimeout();
			}
		}
		fade_->cancelTimeout();
		from_ = level_;
		to_ = goal;
		start_ = now();
		nanoseconds_to_absolutetime(static_cast<uint64_t>(ms) * NSEC_PER_MSEC, &period_);
		fadeStep(this, fade_);
	}

	static void requestFired(OSObject *owner, IOTimerEventSource *) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self) return;
		const uint64_t req = __atomic_exchange_n(&gRequest, 0ULL, __ATOMIC_ACQUIRE);
		if (req >> 63) {
			if (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) > 3u) {
				self->bootDimmed_ = false;
				if (self->bootRestore_) self->bootRestore_->cancelTimeout();
			}
			self->beginFade(static_cast<uint32_t>((req >> 16) & 0xffffu),
			                static_cast<uint32_t>(req & 0xffffu));
		}
	}

	static void bootRestoreFired(OSObject *owner, IOTimerEventSource *sender) {
		NuwaBacklight *self = static_cast<NuwaBacklight *>(owner);
		if (!self || !self->bootDimmed_) return;
		if (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) > 3u) {
			self->bootDimmed_ = false;
			if (__atomic_load_n(&gLastWrittenDbv, __ATOMIC_ACQUIRE) == static_cast<int32_t>(kBootDimLevel)) {
				self->level_ = kBootDimUi;
			}
			const uint32_t target = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
			self->beginFade(target <= kMaxLevel ? target : kInitLevel, 400u);
			return;
		}
		sender->setTimeoutMS(500);
	}

	void publishParams(uint32_t value) {
		OSDictionary *brt = OSDictionary::withCapacity(3);
		OSDictionary *params = OSDictionary::withCapacity(1);
		OSNumber *minN = OSNumber::withNumber(0ULL, 32);
		OSNumber *maxN = OSNumber::withNumber(kMaxLevel, 32);
		OSNumber *curN = OSNumber::withNumber(value, 32);
		if (brt && params && minN && maxN && curN) {
			brt->setObject("min", minN);
			brt->setObject("max", maxN);
			brt->setObject("value", curN);
			params->setObject("brightness", brt);
			setProperty("IODisplayParameters", params);
		}
		OSSafeReleaseNULL(minN);
		OSSafeReleaseNULL(maxN);
		OSSafeReleaseNULL(curN);
		OSSafeReleaseNULL(brt);
		OSSafeReleaseNULL(params);
	}

	static bool impersonate() {
		(void)OSKextLoadKextWithIdentifier("com.apple.driver.AppleARMPlatform");
		const OSSymbol *name = OSSymbol::withCString("AppleARMBacklight");
		gAppleClass = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
		OSSafeReleaseNULL(name);
		return gAppleClass != nullptr;
	}

public:
	static inline NuwaBacklight *gInstance = nullptr;
	void armSleepPower(bool arm) {
		if (!sleepPower_) return;
		if (arm) sleepPower_->setTimeoutMS(kSleepPowerDelayMs);
		else sleepPower_->cancelTimeout();
	}

	bool startBacklight() {
		loop_ = IOWorkLoop::workLoop();
		fade_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::fadeStep);
		request_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::requestFired);
		bootRestore_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::bootRestoreFired);
		sleepPower_ = IOTimerEventSource::timerEventSource(this, &NuwaBacklight::sleepPowerFired);
		if (!loop_ || !fade_ || !request_ || !bootRestore_ || !sleepPower_) return false;
		if (loop_->addEventSource(fade_) != kIOReturnSuccess ||
		    loop_->addEventSource(request_) != kIOReturnSuccess ||
		    loop_->addEventSource(bootRestore_) != kIOReturnSuccess ||
		    loop_->addEventSource(sleepPower_) != kIOReturnSuccess) {
			return false;
		}
		if (impersonate()) {
			setProperty("NativeSandboxGrantProcess", "backboardd");
			setProperty("backlight-control", true);
		}
		unsigned panelHz = 121u; // Default: full-brightness-range Auto 120-60Hz (all DBV)
		(void)PE_parse_boot_argn("nuwa-panel-hz", &panelHz, sizeof(panelHz));
		const uint32_t sanitizedMode = nuwa_panel::PanelRefreshState::sanitizeMode(panelHz);
		unsigned teSync = 1u;
		(void)PE_parse_boot_argn("nuwa-te-sync", &teSync, sizeof(teSync));
		gTeSyncEnabled = (teSync != 0u);
		ensureIntf1Mapped();
		if (gIntf1Va) {
			const uint32_t baseCfg = rdOff(gIntf1Va, nuwa_panel::kTearSyncCfgVsync);
			__atomic_store_n(&gBaseVsyncCfg, baseCfg, __ATOMIC_RELEASE);
			__atomic_store_n(&gCurVsyncCfg, baseCfg, __ATOMIC_RELEASE);
			__atomic_store_n(&gTeBeforeUs, measureTePeriodUsNow(), __ATOMIC_RELEASE);
		}
		gPanelState.mode = sanitizedMode;
		__atomic_store_n(&gPanelMode, sanitizedMode, __ATOMIC_RELEASE);
		const bool preUiBoot = (__atomic_load_n(&native_legacy_swapstat[11], __ATOMIC_RELAXED) <= 3u);
		const uint32_t startDbv = preUiBoot ? kBootDimLevel : uiToDbv(kInitLevel);
		if (gDsiLock) IOLockLock(gDsiLock);
		if (sanitizedMode != 60u && gPanelState.wantsHigh(startDbv)) {
			(void)applyPanelRefreshLocked(startDbv, true);
		} else {
			gPanelState.initialized = true;
			gPanelState.activePeakHz = 60u;
			gPanelState.vsyncHalved = false;
			__atomic_store_n(&gPanelPeakHz, 60u, __ATOMIC_RELEASE);
			__atomic_store_n(&gTeAfterUs, __atomic_load_n(&gTeBeforeUs, __ATOMIC_RELAXED), __ATOMIC_RELEASE);
		}
		if (preUiBoot) {
			const int rcDim = dsiSetBrightness(kBootDimLevel);
			if (rcDim == 0) {
				__atomic_store_n(&gLastWrittenDbv, static_cast<int32_t>(kBootDimLevel), __ATOMIC_RELEASE);
				level_ = kBootDimUi;
				from_ = kBootDimUi;
				to_ = kBootDimUi;
				bootDimmed_ = true;
				__atomic_store_n(&gLastWr, kBootDimLevel, __ATOMIC_RELAXED);
			}
			IOLog("nuwa-backlight: pre-UI boot dim lvl=%u rc=%d\n", kBootDimLevel, rcDim);
		}
		if (gDsiLock) IOLockUnlock(gDsiLock);
		published_ = true;
		__atomic_store_n(&gInstance, this, __ATOMIC_RELEASE);
		if (bootDimmed_) {
			bootRestore_->setTimeoutMS(500);
		}
		publishParams(kInitLevel);
		registerService();
		IOLog("nuwa-backlight: started impersonated=%d ctrl=%08x stat=%08x\n",
		      gAppleClass != nullptr, rd(kDsiCtrl), rd(kDsiStatus));
		return true;
	}

	IOReturn setProperties(OSObject *properties) override {
		OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
		if (!dict) return kIOReturnBadArgument;
		OSNumber *brt = OSDynamicCast(OSNumber, dict->getObject("brightness"));
		if (!brt) return kIOReturnSuccess;
		OSNumber *fadePeriod = OSDynamicCast(OSNumber, dict->getObject("FadePeriod"));
		const int32_t requested = static_cast<int32_t>(brt->unsigned32BitValue());
		const uint32_t goal = requested < 0 ? 0u :
		    (static_cast<uint32_t>(requested) > kMaxLevel ? kMaxLevel : static_cast<uint32_t>(requested));
		__atomic_store_n(&gLastReq, goal, __ATOMIC_RELAXED);
		uint64_t ms = fadePeriod ? ((static_cast<uint64_t>(fadePeriod->unsigned32BitValue()) * 1000ULL) >> 16) : 0ULL;
		if (ms > 5000ULL) ms = 5000ULL;
		IOLog("nuwa-backlight: setProperties req=%d goal=%u ms=%llu\n", requested, goal, ms);
		__atomic_store_n(&gRequest, (1ULL << 63) | (static_cast<uint64_t>(goal) << 16) | ms, __ATOMIC_RELEASE);
		request_->setTimeoutUS(1);
		publishParams(goal);
		return kIOReturnSuccess;
	}

	void postForce(uint32_t level) {
		if (level > kMaxLevel) level = kMaxLevel;
		__atomic_store_n(&gLastReq, level, __ATOMIC_RELAXED);
		__atomic_store_n(&gRequest, (1ULL << 63) | (static_cast<uint64_t>(level) << 16), __ATOMIC_RELEASE);
		if (request_) request_->setTimeoutUS(1);
	}
};

NuwaBacklight::MetaClass NuwaBacklight::gMetaClass;
const OSMetaClass *const NuwaBacklight::metaClass = &NuwaBacklight::gMetaClass;
const OSMetaClass *const NuwaBacklight::superClass = &IOService::gMetaClass;
NuwaBacklight::NuwaBacklight(const OSMetaClass *meta) : IOService(meta) {}
NuwaBacklight::~NuwaBacklight() {}
const OSMetaClass *NuwaBacklight::getMetaClass() const {
	return gAppleClass ? gAppleClass : &gMetaClass;
}
OSMetaClassConstructorInit(NuwaBacklight, IOService, )
OSDefineDefaultStructors(NuwaBacklight, IOService)

extern "C" void nuwa_backlight_get_stats(uint32_t *lastReq, uint32_t *lastWr, int32_t *hz120Rc) {
	if (lastReq) *lastReq = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
	if (lastWr)  *lastWr  = __atomic_load_n(&gLastWr, __ATOMIC_RELAXED);
	if (hz120Rc) *hz120Rc = __atomic_load_n(&gHz120Rc, __ATOMIC_RELAXED);
}

extern "C" void nuwa_panel_get_stats(uint32_t *mode, uint32_t *peakHz, uint32_t *switches,
                                     uint32_t *teBeforeUs, uint32_t *teAfterUs,
                                     uint32_t *vsyncBase, uint32_t *vsyncCur,
                                     uint32_t *lastDbv, int32_t *lastRc) {
	if (mode)       *mode       = __atomic_load_n(&gPanelMode, __ATOMIC_RELAXED);
	if (peakHz)     *peakHz     = __atomic_load_n(&gPanelPeakHz, __ATOMIC_RELAXED);
	if (switches)   *switches   = __atomic_load_n(&gPanelSwitches, __ATOMIC_RELAXED);
	if (teBeforeUs) *teBeforeUs = __atomic_load_n(&gTeBeforeUs, __ATOMIC_RELAXED);
	if (teAfterUs)  *teAfterUs  = __atomic_load_n(&gTeAfterUs, __ATOMIC_RELAXED);
	if (vsyncBase)  *vsyncBase  = __atomic_load_n(&gBaseVsyncCfg, __ATOMIC_RELAXED);
	if (vsyncCur)   *vsyncCur   = __atomic_load_n(&gCurVsyncCfg, __ATOMIC_RELAXED);
	if (lastDbv)    *lastDbv    = __atomic_load_n(&gLastWr, __ATOMIC_RELAXED);
	if (lastRc)     *lastRc     = __atomic_load_n(&gHz120Rc, __ATOMIC_RELAXED);
}

extern "C" uint32_t nuwa_panel_measure_te_us(void) {
	const uint32_t us = measureTePeriodUsNow();
	if (us != 0u) {
		__atomic_store_n(&gTeAfterUs, us, __ATOMIC_RELEASE);
	}
	return us;
}

// Strong override of GopFramebuffer's weak native_legacy_refresh_hz():
// defaults to 120Hz (no new BOOT_ARGS needed), while allowing one-arg rollback via nuwa-panel-hz=60.
extern "C" unsigned native_legacy_refresh_hz(void) {
	unsigned panelHz = 121u;
	(void)PE_parse_boot_argn("nuwa-panel-hz", &panelHz, sizeof(panelHz));
	if (panelHz == 60u) return 60u;
	unsigned vsyncHz = 120u;
	(void)PE_parse_boot_argn("vsync", &vsyncHz, sizeof(vsyncHz));
	if (vsyncHz < 60u || vsyncHz > 240u) vsyncHz = 120u;
	return vsyncHz;
}

extern "C" void nuwa_backlight_force(uint32_t level) {
	if (level > kMaxLevel) level = kMaxLevel;
	if (NuwaBacklight *inst = __atomic_load_n(&NuwaBacklight::gInstance, __ATOMIC_ACQUIRE)) {
		inst->postForce(level);
	}
}

extern "C" bool nuwa_backlight_in_sleep_guard(void) {
	if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) == 0u) return false;
	const uint64_t enterNs = __atomic_load_n(&gSleepEnterNs, __ATOMIC_ACQUIRE);
	if (enterNs == 0ULL) return false;
	uint64_t nowNs = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
	return (nowNs >= enterNs) && ((nowNs - enterNs) < 500000000ULL);
}

extern "C" void sheng_display_standby_notify(bool off) {
	if (!gDsiSleepEnabled || !gDsiVa || __atomic_load_n(&gDsiHalt, __ATOMIC_ACQUIRE)) return;
	bool armSleep = false;
	bool cancelSleep = false;
	if (gDsiLock) IOLockLock(gDsiLock);
	if (off) {
		(void)dsiEnterSleepLocked();
		armSleep = true;
	} else if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) {
		cancelSleep = true;
		if (dsiExitSleepLocked() == 0) {
			const uint32_t req = __atomic_load_n(&gLastReq, __ATOMIC_RELAXED);
			if (req > 0u) {
				const uint32_t mapped = uiToDbv(req);
				const uint32_t clamped =
				    mapped > kMaxLevel ? kMaxLevel : (mapped < kMinLevel ? kMinLevel : mapped);
				if (dsiSetBrightness(clamped) == 0) {
					__atomic_store_n(&gLastWrittenDbv, static_cast<int32_t>(clamped), __ATOMIC_RELEASE);
					__atomic_store_n(&gLastWr, clamped, __ATOMIC_RELAXED);
				}
			}
		}
	}
	if (gDsiLock) IOLockUnlock(gDsiLock);
	if (NuwaBacklight *inst = __atomic_load_n(&NuwaBacklight::gInstance, __ATOMIC_ACQUIRE)) {
		if (armSleep) inst->armSleepPower(true);
		else if (cancelSleep) inst->armSleepPower(false);
	}
}

extern "C" void sheng_display_standby_wait_awake(void) {
	if (__atomic_load_n(&gPanelSleeping, __ATOMIC_ACQUIRE) != 0u) {
		sheng_display_standby_notify(false);
	}
}

extern "C" void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs, uint32_t *spurious, uint32_t *faulted) {
	if (enabled)  *enabled  = __atomic_load_n(&gVblankEnabled, __ATOMIC_RELAXED);
	if (armed)    *armed    = __atomic_load_n(&gVblankWanted, __ATOMIC_RELAXED);
	if (irqs)     *irqs     = __atomic_load_n(&gVblankIrqs, __ATOMIC_RELAXED);
	if (spurious) *spurious = __atomic_load_n(&gVblankSpurious, __ATOMIC_RELAXED);
	if (faulted)  *faulted  = __atomic_load_n(&gVblankFaulted, __ATOMIC_RELAXED);
}

extern "C" int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
	ensureVblankInit();
	if (!__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE)) return -1;
	__atomic_store_n(&gVblankCtx, ctx, __ATOMIC_RELEASE);
	__atomic_store_n(&gVblankCb, cb, __ATOMIC_RELEASE);
	return 0;
}

extern "C" void sheng_dpu_vblank_arm(bool enable) {
	if (!__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE)) return;
	const uint32_t want = enable ? 1u : 0u;
	const uint32_t prev = __atomic_exchange_n(&gVblankWanted, want, __ATOMIC_ACQ_REL);
	if (prev == want) return;
	if (__atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) == 0u) {
		vblankApplyHw(enable);
	}
}

extern "C" uint64_t sheng_dpu_vblank_last_abs(void) {
	return __atomic_load_n(&gLastVblankAbs, __ATOMIC_ACQUIRE);
}

extern "C" void nuwa_backlight_install(void) {
	ensureVblankInit();
	if (gDsiVa) {
		return;
	}
	uint32_t enabled = 1u;
	(void)PE_parse_boot_argn("nuwa-backlight", &enabled, sizeof(enabled));
	if (enabled == 0u) {
		return;
	}
	unsigned dsiSleep = 1u;
	(void)PE_parse_boot_argn("nuwa-dsi-sleep", &dsiSleep, sizeof(dsiSleep));
	gDsiSleepEnabled = (dsiSleep != 0u);
	if (!gDsiLock) {
		gDsiLock = IOLockAlloc();
	}
	IODeviceMemory *mem = IODeviceMemory::withRange(kDsi0Base, kDsi0Size);
	if (!mem) {
		return;
	}
	gDsiMap = mem->map(kIOMapAnywhere | kIOMapInhibitCache);
	mem->release();
	if (!gDsiMap || !gDsiMap->getVirtualAddress() || gDsiMap->getLength() < kDsi0Size) {
		if (gDsiMap) { gDsiMap->release(); gDsiMap = nullptr; }
		return;
	}
	gDsiVa = reinterpret_cast<volatile uint32_t *>(gDsiMap->getVirtualAddress());

	if (!gMetaRegistered) {
		void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
		if (!handle) {
			return;
		}
		nuwa_backlight_static_init();
		if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
			return;
		}
		gMetaRegistered = true;
	}

	NuwaBacklight *bl = OSTypeAlloc(NuwaBacklight);
	if (!bl || !bl->init() || !bl->attach(IOService::getPlatform()) || !bl->startBacklight()) {
		if (bl) bl->release();
		return;
	}
	bl->release();
}

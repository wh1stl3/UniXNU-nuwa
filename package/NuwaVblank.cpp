// SPDX-License-Identifier: BSD-2-Clause-Patent
// Hardware VBlank IRQ (GIC_SPI 83 / INTID 115) for SM8550 MDSS / DPU 9.0
// INTF_1_TEAR RD_PTR on Xiaomi 13 Pro (nuwa), ported from ae91485.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <mach/mach_time.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <stdbool.h>
#include <stdint.h>

extern "C" {
int armcpu_spi_attach(uint32_t intid, bool edge, void (*fn)(void *), void *ctx,
                      uint32_t *outCpu, uint64_t *outAffinity) __attribute__((weak_import));
int armcpu_spi_mask(uint32_t intid, bool masked) __attribute__((weak_import));
int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx);
void sheng_dpu_vblank_arm(bool enable);
uint64_t sheng_dpu_vblank_last_abs(void);
void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs,
                           uint32_t *spurious, uint32_t *faulted);
void nuwa_vblank_get_diag(uint32_t *suspended, int32_t *attachRc);
bool nuwa_vblank_is_suspended(void);
void nuwa_vblank_set_suspended(bool suspended);
}

namespace {

// SM8550 MDSS / DPU 9.0 CMD-mode INTF_1 TEAR RD_PTR VBlank IRQ (mainline Linux
// dpu_hw_interrupts.c + dpu_9_0_sm8550.h):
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
constexpr uint32_t kSpuriousFaultLimit = 256u;

constexpr uint64_t kDsi0PageBase = 0x0ae94000ULL;
constexpr uint64_t kDsi0PageSize = 0x1000ULL;
constexpr uint32_t kDsi0IntCtrlOff = 0x110u;
constexpr uint32_t kDsi0IntStatusClearAll = 0x55115501u; /* W1C status bits; all enable bits = 0 */

IOSimpleLock *gVblankLock = nullptr;
IOMemoryMap *gMdssMap = nullptr;
volatile uint32_t *gMdssVa = nullptr;
IOMemoryMap *gIntf1Map = nullptr;
volatile uint32_t *gIntf1Va = nullptr;
IOMemoryMap *gDsi0Map = nullptr;
volatile uint32_t *gDsi0Va = nullptr;

volatile uint32_t gVblankInitTried = 0;
volatile uint32_t gVblankEnabled = 0;
volatile uint32_t gVblankWanted = 0;
volatile uint32_t gVblankSuspended = 0;
volatile uint32_t gVblankFaulted = 0;
volatile uint32_t gVblankSpurious = 0;
volatile int32_t gVblankAttachRc = 0;
volatile uint64_t gVblankIrqs = 0;
volatile uint64_t gLastVblankAbs = 0;
void (*volatile gVblankCb)(void *) = nullptr;
void *volatile gVblankCtx = nullptr;

inline uint32_t rdOff(volatile uint32_t *base, uint32_t reg) {
	uint32_t v = base[reg / 4u];
	__asm__ volatile("dmb ld" ::: "memory");
	return v;
}

inline void wrOff(volatile uint32_t *base, uint32_t reg, uint32_t value) {
	__asm__ volatile("dsb sy" ::: "memory");
	base[reg / 4u] = value;
	__asm__ volatile("dsb sy" ::: "memory");
}

bool mapPhys(uint64_t phys, uint64_t bytes, IOMemoryMap **outMap, volatile uint32_t **outVa) {
	const uint64_t pageMask = static_cast<uint64_t>(PAGE_SIZE) - 1ull;
	const uint64_t offset = phys & pageMask;
	const uint64_t span = (bytes + offset + pageMask) & ~pageMask;
	IODeviceMemory *mem = IODeviceMemory::withRange(phys - offset, span);
	IOMemoryMap *map = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mem) mem->release();
	if (!map || map->getLength() < offset + bytes || !map->getVirtualAddress()) {
		if (map) map->release();
		return false;
	}
	*outMap = map;
	*outVa = reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress() + offset);
	return true;
}

void vblankApplyHwLocked(bool enable) {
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

void vblankTripFaultLocked(void) {
	__atomic_store_n(&gVblankFaulted, 1u, __ATOMIC_RELEASE);
	if (gIntf1Va) {
		wrOff(gIntf1Va, kIntf1TearIntrEn, rdOff(gIntf1Va, kIntf1TearIntrEn) & ~kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
	}
	if (armcpu_spi_mask != nullptr) {
		(void)armcpu_spi_mask(kMdssGicIntid, true);
	}
}

void nuwaMdssVblankIrq(void *) {
	if (!gMdssVa || !gIntf1Va || !gVblankLock) return;
	void (*cb)(void *) = nullptr;
	void *ctx = nullptr;
	bool fire = false;

	const IOInterruptState state = IOSimpleLockLockDisableInterrupt(gVblankLock);
	if (__atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) != 0u ||
	    __atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) != 0u) {
		wrOff(gIntf1Va, kIntf1TearIntrEn, rdOff(gIntf1Va, kIntf1TearIntrEn) & ~kIntf1TearRdPtrBit);
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
		if (armcpu_spi_mask != nullptr) {
			(void)armcpu_spi_mask(kMdssGicIntid, true);
		}
		IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);
		return;
	}
	(void)rdOff(gMdssVa, kMdssHwIntrStatus);
	const uint32_t tearSt = rdOff(gIntf1Va, kIntf1TearIntrStatus);
	if ((tearSt & kIntf1TearRdPtrBit) != 0u) {
		wrOff(gIntf1Va, kIntf1TearIntrClear, kIntf1TearRdPtrBit);
		cb = __atomic_load_n(&gVblankCb, __ATOMIC_ACQUIRE);
		ctx = __atomic_load_n(&gVblankCtx, __ATOMIC_ACQUIRE);
		fire = true;
	} else if (__atomic_fetch_add(&gVblankSpurious, 1u, __ATOMIC_RELAXED) > kSpuriousFaultLimit) {
		/* Unconditional breaker: any unhandled level-triggered IRQ on shared SPI 115
		 * (including non-MDP DSI0 BIT(4)) must trip fault & mask SPI 115 before Core 0 locks up. */
		vblankTripFaultLocked();
	}
	IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);

	if (fire) {
		__atomic_store_n(&gLastVblankAbs, mach_absolute_time(), __ATOMIC_RELEASE);
		__atomic_fetch_add(&gVblankIrqs, 1ull, __ATOMIC_RELAXED);
		if (cb) cb(ctx);
	}
}

void ensureVblankInit(void) {
	uint32_t expected = 0u;
	if (!__atomic_compare_exchange_n(&gVblankInitTried, &expected, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		while (__atomic_load_n(&gVblankInitTried, __ATOMIC_ACQUIRE) == 1u) {
			IOSleep(1);
		}
		return;
	}
	unsigned hwVb = 1u;
	(void)PE_parse_boot_argn("gop-hw-vblank", &hwVb, sizeof(hwVb));
	if (!hwVb || armcpu_spi_attach == nullptr) {
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	IOSimpleLock *lock = IOSimpleLockAlloc();
	if (!lock) {
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	IOMemoryMap *pMdss = nullptr;
	volatile uint32_t *vaMdss = nullptr;
	IOMemoryMap *pIntf = nullptr;
	volatile uint32_t *vaIntf = nullptr;
	if (!mapPhys(kMdssBase, kMdssSize, &pMdss, &vaMdss) ||
	    !mapPhys(kIntf1PageBase, kIntf1PageSize, &pIntf, &vaIntf)) {
		if (pMdss) pMdss->release();
		if (pIntf) pIntf->release();
		IOSimpleLockFree(lock);
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}
	gVblankLock = lock;
	gMdssMap = pMdss;
	gMdssVa = vaMdss;
	gIntf1Map = pIntf;
	gIntf1Va = vaIntf;

	/* Quiesce any UEFI-left MDP top-level or INTF_1_TEAR interrupt bits before unmasking shared GIC SPI 115. */
	wrOff(gMdssVa, kMdpIntrEnOff, 0u);
	wrOff(gMdssVa, kMdpIntrClearOff, 0xFFFFFFFFu);
	wrOff(gIntf1Va, kIntf1TearIntrEn, 0u);
	wrOff(gIntf1Va, kIntf1TearIntrClear, 0xFFFFFFFFu);

	/* Quiesce any UEFI-left DSI0 IRQ enable/status bits and keep DSI0 page mapped for lock-safe wake clears. */
	{
		IOMemoryMap *pDsi = nullptr;
		volatile uint32_t *vaDsi = nullptr;
		if (mapPhys(kDsi0PageBase, kDsi0PageSize, &pDsi, &vaDsi)) {
			wrOff(vaDsi, kDsi0IntCtrlOff, kDsi0IntStatusClearAll);
			gDsi0Map = pDsi;
			gDsi0Va = vaDsi;
		}
	}

	const uint32_t preSt = rdOff(gMdssVa, kMdssHwIntrStatus);
	if ((preSt & ~kMdssIntrMdpBit) != 0u) {
		IOLog("nuwa-vblank: non-MDP MDSS IRQ pending (0x%x), skipping SPI %u attach\n", preSt, kMdssGicIntid);
		gMdssVa = nullptr;
		gIntf1Va = nullptr;
		gDsi0Va = nullptr;
		if (gMdssMap) { gMdssMap->release(); gMdssMap = nullptr; }
		if (gIntf1Map) { gIntf1Map->release(); gIntf1Map = nullptr; }
		if (gDsi0Map) { gDsi0Map->release(); gDsi0Map = nullptr; }
		IOSimpleLockFree(gVblankLock);
		gVblankLock = nullptr;
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
		return;
	}

	const int attachRc = armcpu_spi_attach(kMdssGicIntid, false, nuwaMdssVblankIrq, nullptr, nullptr, nullptr);
	__atomic_store_n(&gVblankAttachRc, attachRc, __ATOMIC_RELAXED);
	if (attachRc == 0) {
		const IOInterruptState state = IOSimpleLockLockDisableInterrupt(gVblankLock);
		__atomic_store_n(&gVblankEnabled, 1u, __ATOMIC_RELEASE);
		if (__atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) != 0u) {
			vblankApplyHwLocked(false);
			if (armcpu_spi_mask != nullptr) {
				(void)armcpu_spi_mask(kMdssGicIntid, true);
			}
		} else if (__atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u) {
			vblankApplyHwLocked(true);
		}
		IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);
		IOLog("nuwa-vblank: attached GIC SPI %u (DPU 9.0 INTF_1_TEAR RD_PTR)\n", kMdssGicIntid);
		__atomic_store_n(&gVblankInitTried, 2u, __ATOMIC_RELEASE);
	} else {
		gMdssVa = nullptr;
		gIntf1Va = nullptr;
		gDsi0Va = nullptr;
		if (gMdssMap) { gMdssMap->release(); gMdssMap = nullptr; }
		if (gIntf1Map) { gIntf1Map->release(); gIntf1Map = nullptr; }
		if (gDsi0Map) { gDsi0Map->release(); gDsi0Map = nullptr; }
		IOSimpleLockFree(gVblankLock);
		gVblankLock = nullptr;
		/* Retry later if GIC is not ready yet; otherwise latch failure. */
		__atomic_store_n(&gVblankInitTried, (attachRc == kIOReturnNotReady || attachRc == kIOReturnBadArgument) ? 0u : 2u, __ATOMIC_RELEASE);
	}
}

}  // namespace

extern "C" void nuwa_vblank_get_stats(uint32_t *enabled, uint32_t *armed, uint64_t *irqs,
                                      uint32_t *spurious, uint32_t *faulted) {
	if (enabled)  *enabled  = __atomic_load_n(&gVblankEnabled, __ATOMIC_RELAXED);
	if (armed)    *armed    = __atomic_load_n(&gVblankWanted, __ATOMIC_RELAXED);
	if (irqs)     *irqs     = __atomic_load_n(&gVblankIrqs, __ATOMIC_RELAXED);
	if (spurious) *spurious = __atomic_load_n(&gVblankSpurious, __ATOMIC_RELAXED);
	if (faulted)  *faulted  = __atomic_load_n(&gVblankFaulted, __ATOMIC_RELAXED);
}

extern "C" void nuwa_vblank_get_diag(uint32_t *suspended, int32_t *attachRc) {
	if (suspended) *suspended = __atomic_load_n(&gVblankSuspended, __ATOMIC_RELAXED);
	if (attachRc)  *attachRc  = __atomic_load_n(&gVblankAttachRc, __ATOMIC_RELAXED);
}

extern "C" bool nuwa_vblank_is_suspended(void) {
	return __atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) != 0u;
}

extern "C" int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) {
	ensureVblankInit();
	if (!__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE)) return -1;
	if (gVblankLock) {
		const IOInterruptState state = IOSimpleLockLockDisableInterrupt(gVblankLock);
		__atomic_store_n(&gVblankCtx, ctx, __ATOMIC_RELEASE);
		__atomic_store_n(&gVblankCb, cb, __ATOMIC_RELEASE);
		IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);
	} else {
		__atomic_store_n(&gVblankCtx, ctx, __ATOMIC_RELEASE);
		__atomic_store_n(&gVblankCb, cb, __ATOMIC_RELEASE);
	}
	return 0;
}

extern "C" void sheng_dpu_vblank_arm(bool enable) {
	if (!__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE) || !gVblankLock) return;
	const uint32_t want = enable ? 1u : 0u;
	const IOInterruptState state = IOSimpleLockLockDisableInterrupt(gVblankLock);
	const uint32_t prev = __atomic_exchange_n(&gVblankWanted, want, __ATOMIC_ACQ_REL);
	if (prev != want && __atomic_load_n(&gVblankSuspended, __ATOMIC_ACQUIRE) == 0u) {
		vblankApplyHwLocked(enable);
	}
	IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);
}

extern "C" uint64_t sheng_dpu_vblank_last_abs(void) {
	return __atomic_load_n(&gLastVblankAbs, __ATOMIC_ACQUIRE);
}

extern "C" void nuwa_vblank_set_suspended(bool suspended) {
	if (!gVblankLock) {
		__atomic_store_n(&gVblankSuspended, suspended ? 1u : 0u, __ATOMIC_RELEASE);
		return;
	}
	const IOInterruptState state = IOSimpleLockLockDisableInterrupt(gVblankLock);
	__atomic_store_n(&gVblankSuspended, suspended ? 1u : 0u, __ATOMIC_RELEASE);
	if (__atomic_load_n(&gVblankEnabled, __ATOMIC_ACQUIRE) != 0u) {
		if (suspended) {
			vblankApplyHwLocked(false);
			if (armcpu_spi_mask != nullptr) {
				(void)armcpu_spi_mask(kMdssGicIntid, true);
			}
		} else if (__atomic_load_n(&gVblankFaulted, __ATOMIC_ACQUIRE) == 0u) {
			/* Clear any stale DSI0 status bits before unmasking shared SPI 115 (pre-mapped, lock-safe). */
			if (gDsi0Va) {
				wrOff(gDsi0Va, kDsi0IntCtrlOff, kDsi0IntStatusClearAll);
			}
			vblankApplyHwLocked(__atomic_load_n(&gVblankWanted, __ATOMIC_ACQUIRE) != 0u);
			if (armcpu_spi_mask != nullptr) {
				(void)armcpu_spi_mask(kMdssGicIntid, false);
			}
		}
	}
	IOSimpleLockUnlockEnableInterrupt(gVblankLock, state);
}

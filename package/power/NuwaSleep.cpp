/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 platform sleep & screen-off power coordinator for nuwa (Xiaomi 13 Pro).
 * Adapted from pubglite55-UniXNU-nuwa/package/ShengSleep.cpp (BSD-2-Clause-Patent).
 * Default enabled (opt-out via platform-sleep=0, zero default BOOT_ARGS cost).
 * Coordinates ArmCpu wake sources (KPDPWR_N INTID 513), screen-off low-power
 * sleep transitions, USB COM3 safety, and Wi-Fi MHI M3 suspend/resume. */
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

extern "C" {
#include "ShengSleep.h"
#include "NuwaSleepPolicy.h"
}

struct armcpu_sleep_board {
	void (*prepare)(void);
	int (*should_wake)(uint32_t intid);
	void (*restore)(void);
	const uint32_t *wake_spis;
	uint32_t wake_spi_count;
	void (*tick)(void);
	uint32_t tick_s;
};
struct armcpu_sleep_stats {
	uint32_t phase, entries, spurious, last_intid, last_reason, cpu_off_failures;
	uint64_t asleep_ticks;
	uint32_t masked, ticks, unarmed;
};
static_assert(sizeof(armcpu_sleep_board) == 56, "armcpu_sleep_board ABI mismatch");
static_assert(sizeof(armcpu_sleep_stats) == 48, "armcpu_sleep_stats ABI mismatch");

extern "C" {
int armcpu_sleep_register(const struct armcpu_sleep_board *) __attribute__((weak_import));
extern volatile struct armcpu_sleep_stats armcpu_sleep_stats __attribute__((weak_import));
int sheng_buttons_sleep_check(void) __attribute__((weak_import));
int32_t nuwa_usb_vbus_state(void) __attribute__((weak_import));
void nuwa_wifi_sleep_radio(int sleeping) __attribute__((weak_import));
extern volatile uint32_t nuwa_wifi_sleep_stats[4] __attribute__((weak_import));
volatile int32_t nuwa_sleep_stats[8] = {};
}

namespace {
constexpr uint64_t kTlmmBase = 0x0F100000ULL;
constexpr uint64_t kTlmmSize = 0x00100000ULL;
constexpr uint32_t kGpioStride = 0x1000u;
constexpr uint32_t kIntrCfg = 0x8u;

IOMemoryMap *gTlmmMap = nullptr;
uintptr_t gTlmm = 0;
uint32_t gSaved[SHENG_SLEEP_GPIO_COUNT];
uint32_t gAsleep[SHENG_SLEEP_GPIO_COUNT];
volatile int gSource = ShengWakeNone;
const uint32_t kWakeSpisPowerOnly[] = { SHENG_SLEEP_POWER_INTID };
IOLock *gSleepLock = nullptr;
NuwaSleepState gPolicy = {};
volatile uint32_t gWantedDisplayOn = 1u;
volatile uint32_t gSleepWorkPending = 0u;
int gSleepWaitToken = 0;

inline uint64_t nowNs() {
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}
inline volatile uint32_t *tlmmReg(uint32_t gpio, uint32_t offset) {
	return reinterpret_cast<volatile uint32_t *>(gTlmm + static_cast<uintptr_t>(gpio) * kGpioStride + offset);
}
inline void barrier() { __asm__ volatile("dsb sy" ::: "memory"); }

void sleepPrepare() {
	gSource = ShengWakeNone;
	for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
		gSaved[i] = sheng_sleep_pin_usable(i) ? *tlmmReg(i, kIntrCfg) : 0u;
	}
	sheng_sleep_tlmm_mask_all(gSaved, gAsleep);
	for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
		if (sheng_sleep_pin_usable(i) && gAsleep[i] != gSaved[i]) {
			*tlmmReg(i, kIntrCfg) = gAsleep[i];
		}
	}
	barrier();
	nuwa_sleep_stats[1] = nuwa_sleep_stats[1] + 1;
}

int sleepShouldWake(uint32_t intid) {
	if (intid == SHENG_SLEEP_POWER_INTID && &sheng_buttons_sleep_check != nullptr &&
	    sheng_buttons_sleep_check()) {
		gSource = ShengWakePower;
		return 1;
	}
	return 0;
}

void sleepRestore() {
	for (uint32_t i = 0; i < SHENG_SLEEP_GPIO_COUNT; ++i) {
		if (sheng_sleep_pin_usable(i) && gAsleep[i] != gSaved[i]) {
			*tlmmReg(i, kIntrCfg) = gSaved[i];
		}
	}
	barrier();
	if (gSource == ShengWakePower) {
		nuwa_sleep_stats[3] = nuwa_sleep_stats[3] + 1;
	}
}

const armcpu_sleep_board gBoardPowerOnly = {
	sleepPrepare, sleepShouldWake, sleepRestore,
	kWakeSpisPowerOnly, 1u, nullptr, 0u
};

void sleepRegisterThread(void *, wait_result_t) {
	thread_set_thread_name(current_thread(), "nuwa-sleep");
	int rc = -1;
	for (unsigned tries = 0; tries <= 240u; ++tries) {
		rc = armcpu_sleep_register(&gBoardPowerOnly);
		if (rc == 0) break;
		IOSleep(250);
	}
	nuwa_sleep_stats[5] = rc;
	nuwa_sleep_stats[0] = (rc == 0) ? 2 : -3;
	IOLog("nuwa-sleep: ArmCpu sleep register rc=%d (power intid=%u)\n",
	      rc, SHENG_SLEEP_POWER_INTID);
}

void sleepPowerWorkerThread(void *, wait_result_t) {
	thread_set_thread_name(current_thread(), "nuwa-sleep-pwr");
	for (;;) {
		IOLockLock(gSleepLock);
		while (__atomic_exchange_n(&gSleepWorkPending, 0u, __ATOMIC_ACQ_REL) == 0u) {
			IOLockSleep(gSleepLock, &gSleepWaitToken, THREAD_UNINT);
		}
		const bool wantOn = (__atomic_load_n(&gWantedDisplayOn, __ATOMIC_ACQUIRE) != 0u);
		const uint64_t t = nowNs();
		if (!wantOn) {
			const bool usbConnected = (&nuwa_usb_vbus_state != nullptr) && (nuwa_usb_vbus_state() > 0);
			if (nuwa_sleep_policy_enter(&gPolicy, usbConnected, t)) {
				__atomic_store_n(&nuwa_sleep_stats[1], static_cast<int32_t>(gPolicy.entries), __ATOMIC_RELEASE);
				IOLockUnlock(gSleepLock);
				if (&nuwa_wifi_sleep_radio != nullptr) {
					nuwa_wifi_sleep_radio(1);
				}
				IOLockLock(gSleepLock);
				if (&nuwa_wifi_sleep_stats != nullptr) {
					gPolicy.wifi_m3_entries = __atomic_load_n(&nuwa_wifi_sleep_stats[0], __ATOMIC_RELAXED);
				}
				IOLog("nuwa-sleep: screen-off sleep enter #%u usb=%d wifi_m3=%u\n",
				      gPolicy.entries, usbConnected ? 1 : 0, gPolicy.wifi_m3_entries);
				// If a wake arrived while Wi-Fi M3 was entering, wake Wi-Fi right back up.
				if (__atomic_load_n(&gWantedDisplayOn, __ATOMIC_ACQUIRE) != 0u) {
					__atomic_store_n(&gSleepWorkPending, 1u, __ATOMIC_RELEASE);
				}
			}
		} else {
			if (nuwa_sleep_policy_wake(&gPolicy, true, t)) {
				__atomic_store_n(&nuwa_sleep_stats[3], static_cast<int32_t>(gPolicy.pwr_wakes), __ATOMIC_RELEASE);
				IOLockUnlock(gSleepLock);
				if (&nuwa_wifi_sleep_radio != nullptr) {
					nuwa_wifi_sleep_radio(0);
				}
				IOLockLock(gSleepLock);
				IOLog("nuwa-sleep: wake #%u total_asleep_ms=%llu\n",
				      gPolicy.pwr_wakes, gPolicy.total_asleep_ms);
			}
		}
		IOLockUnlock(gSleepLock);
	}
}
} // namespace

extern "C" void nuwa_sleep_on_display_power(bool on) {
	__atomic_store_n(&gWantedDisplayOn, on ? 1u : 0u, __ATOMIC_RELEASE);
	__atomic_store_n(&gSleepWorkPending, 1u, __ATOMIC_RELEASE);
	if (gSleepLock) {
		IOLockWakeup(gSleepLock, &gSleepWaitToken, true);
	}
}

extern "C" void nuwa_sleep_probe(void) {
	static bool started = false;
	if (started) return;
	started = true;
	unsigned enabled = 1u; // Default ON; opt-out via platform-sleep=0
	(void)PE_parse_boot_argn("platform-sleep", &enabled, sizeof(enabled));
	nuwa_sleep_policy_init(&gPolicy, enabled);
	if (enabled == 0u) {
		nuwa_sleep_stats[0] = 0;
		return;
	}
	gSleepLock = IOLockAlloc();
	nuwa_sleep_stats[0] = 1;
	if (&armcpu_sleep_register == nullptr) {
		nuwa_sleep_stats[0] = -1;
		return;
	}
	IODeviceMemory *mem = IODeviceMemory::withRange(kTlmmBase, kTlmmSize);
	gTlmmMap = mem ? mem->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
	if (mem) mem->release();
	if (!gTlmmMap) {
		nuwa_sleep_stats[0] = -2;
		return;
	}
	gTlmm = gTlmmMap->getVirtualAddress();
	thread_t th = nullptr;
	if (kernel_thread_start(sleepRegisterThread, nullptr, &th) == KERN_SUCCESS && th) {
		thread_deallocate(th);
	} else {
		nuwa_sleep_stats[0] = -5;
	}
	thread_t pth = nullptr;
	if (gSleepLock && kernel_thread_start(sleepPowerWorkerThread, nullptr, &pth) == KERN_SUCCESS && pth) {
		thread_deallocate(pth);
	}
}

extern "C" void nuwa_sleep_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	uint32_t armEnt = (&armcpu_sleep_stats != nullptr) ? armcpu_sleep_stats.entries : 0u;
	uint32_t spur = (&armcpu_sleep_stats != nullptr) ? armcpu_sleep_stats.spurious : 0u;
	uint32_t entries = __atomic_load_n(&gPolicy.entries, __ATOMIC_RELAXED) + armEnt;
	uint32_t phase = __atomic_load_n(&gPolicy.phase, __ATOMIC_RELAXED);
	uint32_t wakes = __atomic_load_n(&gPolicy.pwr_wakes, __ATOMIC_RELAXED);
	uint32_t usbInh = __atomic_load_n(&gPolicy.usb_inhibited, __ATOMIC_RELAXED);
	uint64_t asleepMs = __atomic_load_n(&gPolicy.total_asleep_ms, __ATOMIC_RELAXED);
	uint32_t m3 = (&nuwa_wifi_sleep_stats != nullptr)
	              ? __atomic_load_n(&nuwa_wifi_sleep_stats[0], __ATOMIC_RELAXED)
	              : __atomic_load_n(&gPolicy.wifi_m3_entries, __ATOMIC_RELAXED);
	snprintf(buf, cap,
	         "SLEEP st=%d phase=%u entries=%u pwr_wakes=%u wifi_m3=%u usb_inh=%u asleep_ms=%llu spur=%u rc=%d",
	         static_cast<int>(__atomic_load_n(&nuwa_sleep_stats[0], __ATOMIC_RELAXED)),
	         static_cast<unsigned>(phase),
	         static_cast<unsigned>(entries),
	         static_cast<unsigned>(wakes),
	         static_cast<unsigned>(m3),
	         static_cast<unsigned>(usbInh),
	         static_cast<unsigned long long>(asleepMs),
	         static_cast<unsigned>(spur),
	         static_cast<int>(__atomic_load_n(&nuwa_sleep_stats[5], __ATOMIC_RELAXED)));
}

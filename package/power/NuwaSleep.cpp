/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM8550 platform sleep wake-source board adapter for nuwa (Xiaomi 13 Pro).
 * Adapted from pubglite55-UniXNU-nuwa/package/ShengSleep.cpp (BSD-2-Clause-Patent).
 * Uses KPDPWR_N (PMK8550 PON SPMI INTID 513) as wake source; masks all AP-targeted
 * TLMM GPIO interrupts while asleep and restores them on wake.
 * Explicitly gated by boot-arg `platform-sleep=1` (zero default BOOT_ARGS cost,
 * zero interference with OLED DSI 0x28+0x10 or Stage 0 watchdog unless enabled). */
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>

extern "C" {
#include "ShengSleep.h"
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
} // namespace

extern "C" void nuwa_sleep_probe(void) {
	static bool started = false;
	if (started) return;
	started = true;
	unsigned enabled = 0u;
	(void)PE_parse_boot_argn("platform-sleep", &enabled, sizeof(enabled));
	if (enabled == 0u) {
		nuwa_sleep_stats[0] = 0; // framework ready, opt-in via platform-sleep=1
		return;
	}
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
	int rc = armcpu_sleep_register(&gBoardPowerOnly);
	nuwa_sleep_stats[5] = rc;
	nuwa_sleep_stats[0] = (rc == 0) ? 2 : -3;
}

extern "C" void nuwa_sleep_status_row(char *buf, size_t cap) {
	if (!buf || !cap) return;
	uint32_t ent = (&armcpu_sleep_stats != nullptr) ? armcpu_sleep_stats.entries : 0u;
	uint32_t spur = (&armcpu_sleep_stats != nullptr) ? armcpu_sleep_stats.spurious : 0u;
	snprintf(buf, cap, "SLEEP st=%d entries=%u pwr_wakes=%d spur=%u rc=%d (opt-in platform-sleep=1)",
	         static_cast<int>(nuwa_sleep_stats[0]),
	         static_cast<unsigned>(ent),
	         static_cast<int>(nuwa_sleep_stats[3]),
	         static_cast<unsigned>(spur),
	         static_cast<int>(nuwa_sleep_stats[5]));
}

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for ShengSleep.h (SM8550 deep sleep wake-source logic). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/power/ShengSleep.h"

int main(void) {
	/* Reserved secure GPIOs 32..39 must NEVER be touched */
	for (uint32_t g = 32; g < 40; ++g) assert(!sheng_sleep_pin_usable(g));
	assert(sheng_sleep_pin_usable(0));
	assert(sheng_sleep_pin_usable(209));
	assert(!sheng_sleep_pin_usable(210));

	/* tlmm_mask_all masks only AP-targeted GPIO interrupts, leaving other processors untouched */
	uint32_t saved[SHENG_SLEEP_GPIO_COUNT], asleep[SHENG_SLEEP_GPIO_COUNT];
	memset(saved, 0, sizeof(saved));
	saved[10] = (SHENG_SLEEP_TARGET_AP << 5) | SHENG_SLEEP_INTR_ENABLE;
	saved[11] = (2u << 5) | SHENG_SLEEP_INTR_ENABLE; /* non-AP target */
	sheng_sleep_tlmm_mask_all(saved, asleep);
	assert((asleep[10] & SHENG_SLEEP_INTR_ENABLE) == 0);
	assert((asleep[11] & SHENG_SLEEP_INTR_ENABLE) != 0);

	/* Power key wake check (bit 7 in RT or LATCHED) */
	assert(!sheng_sleep_power_wakes(0x00, 0x00));
	assert(sheng_sleep_power_wakes(0x80, 0x00));
	assert(sheng_sleep_power_wakes(0x00, 0x80));

	printf("TEST_SHENG_SLEEP PASS\n");
	return 0;
}

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for NuwaFlashCore.h (PM8550 4-ch dual-LED flash). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../package/flash/NuwaFlashCore.h"

static uint8_t gRegs[256];
static int gWrites;

static int mock_rd(void *ctx, uint8_t reg, uint8_t *val) { (void)ctx; *val = gRegs[reg]; return 0; }
static int mock_wr(void *ctx, uint8_t reg, uint8_t val) { (void)ctx; gRegs[reg] = val; gWrites++; return 0; }
static void mock_sleep(void *ctx, uint32_t us) { (void)ctx; (void)us; }

int main(void) {
	memset(gRegs, 0, sizeof(gRegs));
	gRegs[NUWA_FLASH_REG_REVISION] = NUWA_FLASH_REVISION_V0P1;
	gRegs[NUWA_FLASH_REG_TYPE] = NUWA_FLASH_TYPE_VAL;
	gRegs[NUWA_FLASH_REG_SUBTYPE] = NUWA_FLASH_SUBTYPE_4CH_VAL;

	nuwa_flash_dev_t dev;
	memset(&dev, 0, sizeof(dev));
	dev.bus.read8 = mock_rd;
	dev.bus.write8 = mock_wr;
	dev.bus.sleep_us = mock_sleep;

	assert(nuwa_flash_probe_and_init(&dev) == 0);
	assert(dev.initialized == 1);
	assert((gRegs[NUWA_FLASH_REG_TORCH_CLAMP] & 0x7fu) == NUWA_FLASH_TORCH_CLAMP);

	/* Safe low-brightness torch pulse on -> off */
	assert(nuwa_flash_torch_set(&dev, 60u) == 0);
	assert(dev.torch_on == 1 && dev.torch_ma == 60u);
	assert((gRegs[NUWA_FLASH_REG_MODULE_EN] & NUWA_FLASH_MODULE_EN_BIT) != 0);
	assert((gRegs[NUWA_FLASH_REG_CHAN_EN] & NUWA_FLASH_DUAL_CHAN_MASK) == NUWA_FLASH_DUAL_CHAN_MASK);

	assert(nuwa_flash_torch_set(&dev, 0u) == 0);
	assert(dev.torch_on == 0 && dev.torch_ma == 0u);
	assert((gRegs[NUWA_FLASH_REG_CHAN_EN] & NUWA_FLASH_DUAL_CHAN_MASK) == 0);
	assert((gRegs[NUWA_FLASH_REG_MODULE_EN] & NUWA_FLASH_MODULE_EN_BIT) == 0);

	/* Bad chip ID rejected fail-closed */
	gRegs[NUWA_FLASH_REG_TYPE] = 0xFFu;
	assert(nuwa_flash_probe_and_init(&dev) == -19);
	assert(dev.initialized == 0);

	printf("TEST_NUWA_FLASH PASS (writes=%d)\n", gWrites);
	return 0;
}

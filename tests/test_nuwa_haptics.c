/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../package/haptics/NuwaHapticsCore.h"

typedef struct {
    uint8_t regs[3][256];
    uint32_t writes;
    uint32_t sleeps_us;
} fake_pm8550b_t;

static int fake_read8(void *ctx, nuwa_hap_block_t blk, uint8_t reg, uint8_t *val) {
    fake_pm8550b_t *f = (fake_pm8550b_t *)ctx;
    if ((unsigned)blk >= 3u) return -19;
    *val = f->regs[blk][reg];
    return 0;
}

static int fake_write8(void *ctx, nuwa_hap_block_t blk, uint8_t reg, uint8_t val) {
    fake_pm8550b_t *f = (fake_pm8550b_t *)ctx;
    if ((unsigned)blk >= 3u) return -19;
    f->regs[blk][reg] = val;
    f->writes++;
    if (blk == NUWA_HAP_BLK_CFG && reg == NUWA_HAP_CFG_EN_CTL && (val & NUWA_HAP_EN_BIT)) {
        f->regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_HPWR_INTF] = NUWA_HAP_HPWR_READY;
    }
    return 0;
}

static void fake_sleep_us(void *ctx, uint32_t us) {
    ((fake_pm8550b_t *)ctx)->sleeps_us += us;
}

int main(void) {
    fake_pm8550b_t f;
    memset(&f, 0, sizeof(f));
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_REV1] = 0x00;
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_REV2] = NUWA_HAP_CFG_V4;
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_TYPE] = 0x1Au;
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_SUBTYPE] = 0x0Au;
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_HW_CONFIG] = NUWA_HAP_HV_DRIVER_BIT;
    f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_HPWR_INTF] = NUWA_HAP_HPWR_READY;
    f.regs[NUWA_HAP_BLK_PTN][NUWA_HAP_PTN_REV2] = NUWA_HAP_PTN_V4;
    f.regs[NUWA_HAP_BLK_HBST][NUWA_HAP_HBST_REV2] = 0x02;

    nuwa_hap_dev_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.bus.ctx = &f;
    dev.bus.read8 = fake_read8;
    dev.bus.write8 = fake_write8;
    dev.bus.sleep_us = fake_sleep_us;
    dev.has_hbst = 1u;

    assert(nuwa_hap_probe_and_init(&dev) == 0);
    assert(dev.is_hv == 1u);
    assert(dev.cfg_rev2 == NUWA_HAP_CFG_V4);
    assert(dev.ptn_rev2 == NUWA_HAP_PTN_V4);
    assert(f.regs[NUWA_HAP_BLK_PTN][NUWA_HAP_PTN_PTRN1_CFG + 2u] == 0x7Fu);
    assert(f.regs[NUWA_HAP_BLK_PTN][NUWA_HAP_PTN_PTRN1_CFG + 4u] == 0x01u);
    assert(f.regs[NUWA_HAP_BLK_PTN][NUWA_HAP_PTN_PTRN1_CFG + 5u] == 0x7Fu);
    assert(f.regs[NUWA_HAP_BLK_PTN][NUWA_HAP_PTN_PTRN1_CFG + 8u] == 0x00u);

    assert(nuwa_hap_play_tap(&dev, 500u) == 0);
    assert(dev.taps_ok == 1u);
    assert(dev.errors == 0u);
    assert(f.regs[NUWA_HAP_BLK_CFG][NUWA_HAP_CFG_SPMI_PLAY] == (NUWA_HAP_BRAKE_EN_BIT | NUWA_HAP_PAT_SRC_PATTERN1));

    assert(nuwa_hap_play_click(&dev, 0x40u) == 0);
    assert(dev.taps_ok == 2u);
    assert(dev.errors == 0u);

    assert(nuwa_hap_play_direct(&dev, 750u, 25u) == 0);
    assert(dev.pulses_ok == 1u);
    assert(dev.errors == 0u);

    assert(nuwa_hap_stream_start_or_update(&dev, 0x40u) == 0);
    assert(dev.streaming == 1u);
    assert(nuwa_hap_stream_stop(&dev) == 0);
    assert(dev.streaming == 0u);

    printf("TEST_NUWA_HAPTICS PASS (writes=%u taps=%u pulses=%u)\n",
           f.writes, dev.taps_ok, dev.pulses_ok);
    return 0;
}

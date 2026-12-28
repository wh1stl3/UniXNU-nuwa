/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Host ASan+UBSan unit test for nuwa PM8550B HAP525_HV tiered haptics core (#33). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../package/NuwaHapticsCore.h"

struct fake_pmic {
    uint8_t cfg[256];
    uint8_t ptn[256];
    uint8_t hbst[256];
    uint32_t vmax_writes;
    uint32_t en_writes;
    uint32_t direct_writes;
    uint32_t last_sleep_us;
    uint64_t total_sleep_us;
    uint8_t force_hpwr_busy;
};

static uint8_t *blk_mem(struct fake_pmic *p, nuwa_hap_block_t blk) {
    if (blk == NUWA_HAP_BLK_CFG) return p->cfg;
    if (blk == NUWA_HAP_BLK_PTN) return p->ptn;
    return p->hbst;
}

static int fake_read8(void *ctx, nuwa_hap_block_t blk, uint8_t reg, uint8_t *val) {
    struct fake_pmic *p = (struct fake_pmic *)ctx;
    if (blk == NUWA_HAP_BLK_CFG && reg == NUWA_HAP_CFG_HPWR_INTF) {
        *val = p->force_hpwr_busy ? 0x01u : ((p->cfg[NUWA_HAP_CFG_EN_CTL] & NUWA_HAP_EN_BIT) ? 0x03u : 0x00u);
        return 0;
    }
    *val = blk_mem(p, blk)[reg];
    return 0;
}

static int fake_write8(void *ctx, nuwa_hap_block_t blk, uint8_t reg, uint8_t val) {
    struct fake_pmic *p = (struct fake_pmic *)ctx;
    blk_mem(p, blk)[reg] = val;
    if (blk == NUWA_HAP_BLK_CFG && reg == NUWA_HAP_CFG_VMAX) p->vmax_writes++;
    if (blk == NUWA_HAP_BLK_CFG && reg == NUWA_HAP_CFG_EN_CTL) p->en_writes++;
    if (blk == NUWA_HAP_BLK_PTN && reg == NUWA_HAP_PTN_DIRECT_PLAY) p->direct_writes++;
    return 0;
}

static void fake_sleep_us(void *ctx, uint32_t us) {
    struct fake_pmic *p = (struct fake_pmic *)ctx;
    p->last_sleep_us = us;
    p->total_sleep_us += us;
    if (p->cfg[NUWA_HAP_CFG_EN_CTL] & NUWA_HAP_EN_BIT) {
        if (!(p->cfg[NUWA_HAP_CFG_SPMI_PLAY] & NUWA_HAP_PLAY_EN_BIT)) {
            p->cfg[NUWA_HAP_CFG_EN_CTL] = 0u;
        }
    }
}

static void init_model(struct fake_pmic *p, nuwa_hap_dev_t *d) {
    memset(p, 0, sizeof(*p));
    memset(d, 0, sizeof(*d));
    p->cfg[NUWA_HAP_CFG_REV1] = 0x01u;
    p->cfg[NUWA_HAP_CFG_REV2] = NUWA_HAP_CFG_V4;
    p->ptn[NUWA_HAP_PTN_REV2] = NUWA_HAP_PTN_V4;
    p->cfg[NUWA_HAP_CFG_HW_CONFIG] = NUWA_HAP_HV_DRIVER_BIT;
    p->cfg[NUWA_HAP_CFG_VMAX_HDRM] = 0x80u; /* bit 7 must stay preserved */
    p->hbst[NUWA_HAP_HBST_REV1] = 0x02u;
    p->hbst[NUWA_HAP_HBST_REV2] = 0x01u;
    p->hbst[NUWA_HAP_HBST_CLAMP] = NUWA_HAP_CLAMP_5V_BIT;

    d->bus.read8 = fake_read8;
    d->bus.write8 = fake_write8;
    d->bus.sleep_us = fake_sleep_us;
    d->bus.ctx = p;
    d->has_hbst = 1u;
}

int main(void) {
    /* 1. Pure helpers */
    assert(nuwa_hap_clamp_tlra_us(0u) == 7692u);
    assert(nuwa_hap_clamp_tlra_us(5000u) == 7142u);
    assert(nuwa_hap_clamp_tlra_us(9999u) == 8333u);
    assert(nuwa_hap_clamp_tlra_us(7692u) == 7692u);
    assert(nuwa_hap_encode_tlra(7692u) == 0x0602u);
    assert(nuwa_hap_vmax_headroom_code(2200u) == 10u);
    assert(nuwa_hap_vmax_headroom_code(3600u) == 20u);
    assert(nuwa_hap_vmax_headroom_code(7500u) == 30u);
    assert(nuwa_hap_shape_stream_amp(0u, 0u) == 0u);
    assert(nuwa_hap_shape_stream_amp(30u, 0u) == 30u);
    assert(nuwa_hap_shape_stream_amp(127u, 5u) == 127u);
    assert(nuwa_hap_shape_stream_amp(127u, 6u) == 77u);
    assert(nuwa_hap_shape_stream_amp(40u, 10u) == 40u);

    /* 2. Reject invalid rev without modifying config */
    struct fake_pmic p;
    nuwa_hap_dev_t d;
    init_model(&p, &d);
    p.cfg[NUWA_HAP_CFG_REV2] = 0x02u;
    assert(nuwa_hap_probe_and_init(&d) == -106);
    assert(p.vmax_writes == 0u);

    /* 3. Valid init checks */
    init_model(&p, &d);
    assert(nuwa_hap_probe_and_init(&d) == 0);
    assert(d.initialized == 1u);
    assert(d.is_hv == 1u);
    assert(d.clamp_5v == 1u);
    assert(p.cfg[NUWA_HAP_CFG_EN_CTL] == 0u);
    assert((p.cfg[NUWA_HAP_CFG_TRIG_PRIORITY] & NUWA_HAP_SWR_IGNORE_BIT) != 0u);
    assert((p.cfg[NUWA_HAP_CFG_AUTORES_CFG] & NUWA_HAP_AUTORES_EN_BIT) == 0u);
    assert(p.cfg[NUWA_HAP_CFG_TLRA_OL_HIGH] == 0x06u && p.cfg[NUWA_HAP_CFG_TLRA_OL_LOW] == 0x02u);
    assert(p.ptn[NUWA_HAP_PTN_BRAKE_AMP + 0] == 0xFFu);
    assert(p.ptn[NUWA_HAP_PTN_BRAKE_AMP + 1] == 0x3Fu);
    assert(p.ptn[NUWA_HAP_PTN_BRAKE_AMP + 2] == 0x1Fu);
    /* 1-cycle PATTERN1 waveform (+127, -127, 0...) */
    assert(p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 1] == 0x00u && p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 2] == 0x7Fu);
    assert(p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 4] == 0x01u && p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 5] == 0x7Fu);
    assert(p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 7] == 0x00u && p.ptn[NUWA_HAP_PTN_PTRN1_CFG + 8] == 0x00u);
    /* Bit 7 of VMAX_HDRM preserved */
    assert(p.cfg[NUWA_HAP_CFG_VMAX_HDRM] == (0x80u | 10u));

    /* 4. Crisp 1-cycle PATTERN1 tap */
    p.total_sleep_us = 0u;
    assert(nuwa_hap_play_tap(&d, 1000u) == 0);
    assert(p.cfg[NUWA_HAP_CFG_VMAX] == 72u); /* 3600 / 50 */
    assert(p.cfg[NUWA_HAP_CFG_VMAX_HDRM] == (0x80u | 20u));
    assert((p.cfg[NUWA_HAP_CFG_AUTORES_CFG] & NUWA_HAP_AUTORES_EN_BIT) == 0u);
    assert(p.cfg[NUWA_HAP_CFG_SPMI_PLAY] == (NUWA_HAP_BRAKE_EN_BIT | NUWA_HAP_PAT_SRC_PATTERN1));
    assert(p.cfg[NUWA_HAP_CFG_EN_CTL] == 0u);
    assert(d.taps_ok == 1u);

    /* 5. Light single-bucket click */
    p.vmax_writes = 0u;
    p.en_writes = 0u;
    assert(nuwa_hap_stream_start_or_update(&d, 30u) == 0);
    assert(d.streaming == 1u && d.burst_buckets == 0u);
    assert(p.cfg[NUWA_HAP_CFG_VMAX] == 72u);
    assert(p.cfg[NUWA_HAP_CFG_VMAX_HDRM] == (0x80u | 20u));
    assert(p.ptn[NUWA_HAP_PTN_DIRECT_PLAY] == 30u);
    assert((p.cfg[NUWA_HAP_CFG_AUTORES_CFG] & NUWA_HAP_AUTORES_EN_BIT) == 0u);
    assert(nuwa_hap_stream_stop(&d) == 0);
    assert(d.clicks_short == 1u && d.streaming == 0u && p.cfg[NUWA_HAP_CFG_EN_CTL] == 0u);

    /* 6. Sustained continuous buzz (>6 buckets at constant max amp): zero VMAX rewrite, soft-clamps to 77 at bucket 6 */
    p.vmax_writes = 0u;
    p.en_writes = 0u;
    p.direct_writes = 0u;
    assert(nuwa_hap_stream_start_or_update(&d, 127u) == 0);
    assert(p.vmax_writes == 1u && p.en_writes == 1u && p.ptn[NUWA_HAP_PTN_DIRECT_PLAY] == 127u);
    for (int i = 1; i < 6; ++i) {
        assert(nuwa_hap_stream_start_or_update(&d, 127u) == 0);
        assert(p.ptn[NUWA_HAP_PTN_DIRECT_PLAY] == 127u);
    }
    assert(nuwa_hap_stream_start_or_update(&d, 127u) == 0); /* bucket 6 triggers hold clamp */
    assert(d.bursts_held == 1u);
    assert(p.ptn[NUWA_HAP_PTN_DIRECT_PLAY] == 77u);
    assert(p.vmax_writes == 1u); /* zero VMAX rewrite */
    assert(p.en_writes == 1u);   /* zero EN_CTL toggle */
    assert(nuwa_hap_stream_stop(&d) == 0);
    assert(d.burst_buckets == 0u);

    /* 7. Fresh click after long buzz gets full transient headroom again */
    assert(nuwa_hap_stream_start_or_update(&d, 120u) == 0);
    assert(p.ptn[NUWA_HAP_PTN_DIRECT_PLAY] == 120u);
    assert(nuwa_hap_stream_stop(&d) == 0);

    /* 8. HPWR busy recovery */
    p.force_hpwr_busy = 1u;
    assert(nuwa_hap_stream_start_or_update(&d, 90u) == -16);
    assert(d.streaming == 0u && p.cfg[NUWA_HAP_CFG_EN_CTL] == 0u);

    puts("TEST_NUWA_HAPTICS PASS");
    return 0;
}

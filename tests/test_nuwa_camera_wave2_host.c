/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "NuwaCamAecCore.h"
#include "NuwaCamProbeCore.h"
#include "../camera/NuwaCameraFormats.h"

extern bool nuwa_vfs_path_allowed(const char *path);
uint64_t mach_absolute_time(void) { return 0u; }

static void test_sensor_table_and_dma(void) {
    assert(nuwa_cam_validate_sensor_table() == 0);
    /* Verify ultra (sensor 2) and tele (sensor 3) GPIOs match nuwa stock DTBO. */
    assert(kNuwaCamSensors[2].sda_gpio == 114u && kNuwaCamSensors[2].scl_gpio == 115u);
    assert(kNuwaCamSensors[3].sda_gpio == 110u && kNuwaCamSensors[3].scl_gpio == 111u);
    assert(kNuwaCamSensors[2].csiphy_index == 5u && kNuwaCamSensors[3].csiphy_index == 3u);

    /* Shared rails must remain protected. */
    assert(nuwa_cam_rail_is_shared("bobb2") == 1);
    assert(nuwa_cam_rail_is_shared("ldom5") == 1);
    assert(nuwa_cam_rail_is_shared("ldoe1") == 1);
    assert(nuwa_cam_rail_is_shared("ldom1") == 0);

    /* 24 MiB DMA pool with 0xBF0000 slot stride holds OV32C and S5KJN1 RAW10 frames. */
    const uint32_t total = 24u * 1024u * 1024u;
    const uint32_t slot = 0xBF0000u;
    const uint32_t ctrl = 0x17E0000u;
    assert(nuwa_cam_validate_dma_layout(4080u, 1836u, slot, ctrl, total) == 0);  /* OV32C */
    assert(nuwa_cam_validate_dma_layout(5104u, 2296u, slot, ctrl, total) == 0);  /* S5KJN1 */
    /* Old 8 MiB slot rejects S5KJN1 11.18 MiB frame. */
    assert(nuwa_cam_validate_dma_layout(5104u, 2296u, 8u * 1024u * 1024u, 0xFF0000u, 16u * 1024u * 1024u) != 0);
}

static void test_camera_formats(void) {
    const size_t back_n = sizeof(kNuwaBackFormats) / sizeof(kNuwaBackFormats[0]);
    const size_t front_n = sizeof(kNuwaFrontFormats) / sizeof(kNuwaFrontFormats[0]);
    assert(back_n < 28u && front_n < 28u);
    assert(back_n >= NUWA_BACK_PRIMARY_FORMAT_COUNT);
    assert(front_n >= NUWA_FRONT_PRIMARY_FORMAT_COUNT);

    for (size_t i = 0u; i < NUWA_BACK_PRIMARY_FORMAT_COUNT; ++i) {
        const NuwaStreamFormatSpec *f = &kNuwaBackFormats[i];
        if (f->sifr && !f->binned) assert(f->sifrBin == 1u);
        assert(f->fesW == 0 || f->fesW <= f->sensorW);
        assert(f->fesH == 0 || f->fesH <= f->sensorH);
    }
    for (size_t i = 0u; i < NUWA_FRONT_PRIMARY_FORMAT_COUNT; ++i) {
        const NuwaStreamFormatSpec *f = &kNuwaFrontFormats[i];
        if (f->sifr && !f->binned) assert(f->sifrBin == 1u);
        assert(f->fesW == 0 || f->fesW <= f->sensorW);
        assert(f->fesH == 0 || f->fesH <= f->sensorH);
    }
}

static void test_aec_bounds(void) {
    NuwaCamAecState ov, s5k;
    nuwa_cam_aec_init_ov32c(&ov);
    nuwa_cam_aec_init_s5kjn1(&s5k);

    /* Pitch black: must clamp cleanly at max_exp/max_gain without overflow. */
    for (int i = 0; i < 40; ++i) {
        (void)nuwa_cam_aec_step(&ov, 0u, 110u);
        (void)nuwa_cam_aec_step(&s5k, 0u, 110u);
        assert(ov.exposure_lines >= ov.min_exp && ov.exposure_lines <= ov.max_exp);
        assert(ov.gain_reg >= ov.min_gain && ov.gain_reg <= ov.max_gain);
        assert(s5k.exposure_lines >= s5k.min_exp && s5k.exposure_lines <= s5k.max_exp);
        assert(s5k.gain_reg >= s5k.min_gain && s5k.gain_reg <= s5k.max_gain);
    }
    assert(ov.exposure_lines == ov.max_exp && ov.gain_reg == ov.max_gain);
    assert(s5k.exposure_lines == s5k.max_exp && s5k.gain_reg == s5k.max_gain);

    /* Overexposed: must clamp cleanly at min_exp/min_gain. */
    for (int i = 0; i < 40; ++i) {
        (void)nuwa_cam_aec_step(&ov, 255u, 110u);
        (void)nuwa_cam_aec_step(&s5k, 255u, 110u);
    }
    assert(ov.exposure_lines == ov.min_exp && ov.gain_reg == ov.min_gain);
    assert(s5k.exposure_lines == s5k.min_exp && s5k.gain_reg == s5k.min_gain);
}

static void test_dcim_allowlist(void) {
    assert(nuwa_vfs_path_allowed("/private/var/mobile/Media/DCIM") == true);
    assert(nuwa_vfs_path_allowed("/private/var/mobile/Media/DCIM/100APPLE") == true);
    assert(nuwa_vfs_path_allowed("/private/var/mobile/Media/DCIM/100APPLE/../secret") == false);
    assert(nuwa_vfs_path_allowed("/private/var/mobile/Media/Other") == false);
}

static void test_csiphy_settle_cnt(void) {
    assert(nuwa_cam_csiphy_settle_cnt(0ULL, 400000000ULL) == 0u);
    assert(nuwa_cam_csiphy_settle_cnt(857600000ULL, 0ULL) == 0u);
    /* S5KJN1 857.6 MHz link @ 400 MHz CSIPHY timer -> raw=35 -> settle=29 (0x1d). */
    assert(nuwa_cam_csiphy_settle_cnt(857600000ULL, 400000000ULL) == 0x1du);
}

int main(void) {
    test_sensor_table_and_dma();
    test_camera_formats();
    test_aec_bounds();
    test_dcim_allowlist();
    test_csiphy_settle_cnt();
    printf("test_nuwa_camera_wave2_host: PASS\n");
    return 0;
}

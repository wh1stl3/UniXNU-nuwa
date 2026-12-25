/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C Xiaomi 13 Pro (nuwa, SM8550) camera sensor parameter table extracted read-only
 * from stock OS4.0.2.0.XMBCNXM dtbo.img (entry_44_id0_rev0.dts, "Qualcomm Technologies, Inc. 8550 nuwa").
 *
 * SAFETY:
 *   - Default-OFF gate: only run when boot-arg nuwa-cam-probe=1 is passed.
 *   - Shared rails (bob/ldom5/ldob14/ldob16/ldoc2) MUST NEVER be turned off after enable.
 *   - Rails with voltage_mv == 0 inherit their default voltage from base kalama DTB (vendor_boot);
 *     do NOT vote guessed voltages for them on live hardware. */
#ifndef NUWA_CAM_PROBE_CORE_H
#define NUWA_CAM_PROBE_CORE_H

#include <stdint.h>

#define NUWA_CAM_SENSOR_COUNT 4u

typedef struct {
    const char *name;
    const char *sensor_model;
    uint8_t cell_index;
    uint8_t cci_bus;        /* 0 = cam_cci0, 1 = cam_cci1 */
    uint8_t cci_master;
    uint16_t mclk_gpio;
    uint32_t mclk_hz;
    uint16_t reset_gpio;
    uint16_t avdd_gpio;     /* 0 if PMIC-supplied */
    uint32_t avdd_mv;       /* gpio-regulator fixed voltage (mV), 0 if none */
    uint16_t avdd2_gpio;    /* wide only: GPIO 66 (1800 mV) */
    uint16_t ois_vaf_gpio;  /* wide only: GPIO 6 (5000 mV) */
    const char *vio_rail;   /* shared L5M (ldom5) */
    const char *vdig_rail;
    uint32_t vdig_mv;       /* 0 = inherit from base kalama DTB */
    const char *vana_rail;  /* NULL if gpio-regulator */
    const char *vaf_rail;
    const char *bob_rail;   /* shared BOB2 (bobb2), min 2704 mV / init 2720 mV */
    uint8_t i2c_addr_7bit;  /* expected 7-bit CCI/I2C address (0 = confirm on Phase 1) */
} NuwaCamSensorSpec;

static const NuwaCamSensorSpec kNuwaCamSensors[NUWA_CAM_SENSOR_COUNT] = {
    {
        "wide", "IMX989", 0u, 0u, 1u, 102u, 19200000u, 118u,
        69u, 2900u, 66u, 6u,
        "ldom5", "ldom2", 0u, NULL, "ldob14", "bobb2", 0x00u
    },
    {
        "front", "OV32C", 1u, 1u, 1u, 104u, 19200000u, 120u,
        0u, 0u, 0u, 0u,
        "ldom5", "ldom1", 1104u, "ldom3", NULL, NULL, 0x10u
    },
    {
        "ultra", "S5KJN1", 2u, 1u, 0u, 101u, 19200000u, 117u,
        91u, 2800u, 0u, 0u,
        "ldom5", "ldoc1", 0u, NULL, NULL, "bobb2", 0x00u
    },
    {
        "tele", "S5KJN1", 3u, 0u, 0u, 103u, 19200000u, 119u,
        57u, 2800u, 0u, 0u,
        "ldom5", "ldoc2", 0u, NULL, "ldob16", "bobb2", 0x00u
    },
};

static inline int nuwa_cam_rail_is_shared(const char *rail)
{
    if (!rail) return 0;
    const char *const shared[] = {"bobb1", "bobb2", "ldom5", "ldob14", "ldob16", "ldoc2"};
    for (unsigned i = 0; i < sizeof(shared) / sizeof(shared[0]); ++i) {
        const char *a = rail, *b = shared[i];
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (*a == 0 && *b == 0) return 1;
    }
    return 0;
}

static inline int nuwa_cam_probe_allowed(int boot_arg_cam_probe, const NuwaCamSensorSpec *spec)
{
    if (boot_arg_cam_probe != 1 || !spec) return 0;
    return (spec->mclk_hz == 19200000u && spec->mclk_gpio > 0u && spec->reset_gpio > 0u) ? 1 : 0;
}

#endif /* NUWA_CAM_PROBE_CORE_H */

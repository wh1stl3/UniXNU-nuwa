/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure-C Xiaomi 13 Pro (nuwa, SM8550) camera sensor parameter table extracted read-only
 * from stock OS4.0.2.0.XMBCNXM dtbo.img (entry_44_id0_rev0.dts) + base vendor_boot_b.img
 * Kalama DTB (base_03.dts).
 *
 * SAFETY:
 *   - Default-OFF gate: only run when boot-arg nuwa-cam-probe=1 or camera=1 is passed.
 *   - Shared rails (bobb1/bobb2/ldom5/ldob14/ldob16/ldoc2/ldoe1/ldoe3) MUST NEVER be turned off.
 *   - Every voltage below is 100% verified from nuwa stock DTB/DTBO (no guessed votes). */
#ifndef NUWA_CAM_PROBE_CORE_H
#define NUWA_CAM_PROBE_CORE_H

#include <stdint.h>

#define NUWA_CAM_SENSOR_COUNT 4u

typedef struct {
    const char *name;
    const char *sensor_model;
    uint8_t cell_index;
    uint8_t cci_bus;        /* 0 = cam_cci0 (0xac15000), 1 = cam_cci1 (0xac16000) */
    uint8_t cci_master;
    uint8_t csiphy_index;   /* nuwa DTBO csiphy-sd-index: wide=2, front=4, ultra=5, tele=3 */
    uint16_t sda_gpio;
    uint16_t scl_gpio;
    uint16_t mclk_gpio;
    uint32_t mclk_hz;
    uint32_t mclk_rcg;      /* CAMCC MCLK RCG offset (fuxi/SM8550 mainline camcc) */
    uint32_t mclk_cbcr;     /* CAMCC MCLK CBCR offset */
    uint16_t reset_gpio;
    uint16_t avdd_gpio;     /* 0 if PMIC-supplied */
    uint32_t avdd_mv;       /* gpio-regulator fixed voltage (mV), 0 if none */
    uint16_t avdd2_gpio;    /* wide only: GPIO 66 (1800 mV) */
    uint16_t ois_vaf_gpio;  /* wide only: GPIO 6 (5000 mV) */
    const char *vio_rail;   /* shared L5M (ldom5) 1800 mV */
    uint32_t vio_mv;
    const char *vdig_rail;
    uint32_t vdig_mv;
    const char *vana_rail;  /* NULL if gpio-regulator */
    uint32_t vana_mv;
    const char *vaf_rail;
    uint32_t vaf_mv;
    const char *bob_rail;   /* shared BOB2 (bobb2) 2720 mV */
    uint32_t bob_mv;
    uint8_t i2c_slave_7bit;
    uint8_t i2c_aon_7bit;   /* OV32C AON wake address (0x18), 0 if none */
    uint16_t id_reg;
    uint8_t id_bytes;
} NuwaCamSensorSpec;

static const NuwaCamSensorSpec kNuwaCamSensors[NUWA_CAM_SENSOR_COUNT] = {
    {
        "wide", "IMX989", 0u, 0u, 1u, 2u, 112u, 113u,
        102u, 19200000u, 0x15260u, 0x1538cu, 118u,
        69u, 2900u, 66u, 6u,
        "ldom5", 1800u, "ldom2", 1056u, NULL, 0u, "ldob14", 3200u, "bobb2", 2720u,
        0x10u, 0x00u, 0x0016u, 2u
    },
    {
        "front", "OV32C", 1u, 1u, 1u, 4u, 208u, 209u,
        104u, 19200000u, 0x154c0u, 0x155ecu, 120u,
        0u, 0u, 0u, 0u,
        "ldom5", 1800u, "ldom1", 1104u, "ldom3", 2800u, NULL, 0u, NULL, 0u,
        0x10u, 0x18u, 0x300au, 3u
    },
    {
        "ultra", "S5KJN1", 2u, 1u, 0u, 5u, 114u, 115u,
        101u, 19200000u, 0x15130u, 0x1525cu, 117u,
        91u, 2800u, 0u, 0u,
        "ldom5", 1800u, "ldoc1", 1056u, NULL, 0u, NULL, 0u, "bobb2", 2720u,
        0x10u, 0x00u, 0x0000u, 2u
    },
    {
        "tele", "S5KJN1", 3u, 0u, 0u, 3u, 110u, 111u,
        103u, 19200000u, 0x15390u, 0x154bcu, 119u,
        57u, 2800u, 0u, 0u,
        "ldom5", 1800u, "ldoc2", 1056u, NULL, 0u, "ldob16", 2800u, "bobb2", 2720u,
        0x10u, 0x00u, 0x0000u, 2u
    },
};

static inline int nuwa_cam_rail_is_shared(const char *rail)
{
    if (!rail) return 0;
    const char *const shared[] = {"bobb1", "bobb2", "ldom5", "ldob14", "ldob16", "ldoc2", "ldoe1", "ldoe3"};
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
    return (spec->mclk_hz == 19200000u && spec->mclk_gpio > 0u && spec->reset_gpio > 0u &&
            spec->vio_mv > 0u && spec->vdig_mv > 0u) ? 1 : 0;
}

static inline int nuwa_cam_validate_sensor_table(void)
{
    for (unsigned i = 0u; i < NUWA_CAM_SENSOR_COUNT; ++i) {
        const NuwaCamSensorSpec *a = &kNuwaCamSensors[i];
        if (!a->name || !a->sensor_model || a->csiphy_index >= 6u || a->mclk_hz != 19200000u) return -1;
        if (a->cci_bus > 1u || a->cci_master > 1u) return -2;
        if (a->scl_gpio != (uint16_t)(a->sda_gpio + 1u)) return -3;
        const int ok_gpio = (a->sda_gpio == 110u || a->sda_gpio == 112u ||
                             a->sda_gpio == 114u || a->sda_gpio == 208u);
        if (!ok_gpio) return -4;
        for (unsigned j = i + 1u; j < NUWA_CAM_SENSOR_COUNT; ++j) {
            const NuwaCamSensorSpec *b = &kNuwaCamSensors[j];
            if (a->cci_bus == b->cci_bus && a->cci_master == b->cci_master) return -5;
            if (a->sda_gpio == b->sda_gpio || a->csiphy_index == b->csiphy_index) return -6;
        }
    }
    return 0;
}

static inline int nuwa_cam_validate_dma_layout(uint32_t stride,
                                               uint32_t height,
                                               uint32_t slot_stride,
                                               uint32_t ctrl_offset,
                                               uint32_t total_bytes)
{
    if (!stride || !height || !slot_stride || !total_bytes) return -1;
    const uint64_t frame_bytes = (uint64_t)stride * (uint64_t)height;
    if (frame_bytes > (uint64_t)slot_stride) return -2;
    if ((uint64_t)slot_stride * 2ULL > (uint64_t)ctrl_offset) return -3;
    if ((uint64_t)ctrl_offset + 4096ULL > (uint64_t)total_bytes) return -4;
    return 0;
}

#endif /* NUWA_CAM_PROBE_CORE_H */

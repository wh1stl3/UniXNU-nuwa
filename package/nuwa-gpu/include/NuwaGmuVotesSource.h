/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Generated offline by UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py.
 * DTB: /mnt/d/Code/PortingiOS/nuwa/uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb (sha256=a7931407f09bf3d7aba4956ce92f7ef8d33b239c82e16af6c2c779bb78a97bd9)
 * DTS: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/sm8550-xiaomi-nuwa.dts (sha256=b1e8c21813f70e9fe8205309e4bafd24bf1204c2fb1afba0219e19753d9b2f37)
 * Recovery FDT doc: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md
 * Do not edit by hand; values marked UNKNOWN must be qualified on device. */

#ifndef NUWA_GMU_VOTES_SOURCE_H
#define NUWA_GMU_VOTES_SOURCE_H
#include <stdint.h>

#define NUWA_GMU_VOTES_CHIP_ID UINT32_C(0x43050a01) /* /soc@0/gpu@3d00000 @ 0xb924 */

/* /soc@0/gpu@3d00000/opp-table @ 0xbae8 (dts line 2492);
 * index 0 is the synthetic off sentinel required by a6xx_gmu_build_freq_table / AdrenoHfiStartupValidate.
 * Note: nuwa DT has NO opp-supported-hw speed-bin masks and NO qcom,opp-acd-level properties. */
#define NUWA_GMU_GPU_OPP_COUNT 9u
#define NUWA_GMU_BW_COUNT 6u
#define NUWA_GMU_CX_OPP_COUNT 3u
#define NUWA_GMU_BCM_COUNT 3u
#define NUWA_GMU_GPU_OPP_HAS_ACD 0u /* qcom,opp-acd-level absent on all nuwa GPU OPPs */

static const uint64_t nuwa_gpu_opp_hz[NUWA_GMU_GPU_OPP_COUNT] = {
    UINT64_C(0), /* off sentinel (a6xx_gmu.c:1890) */
    UINT64_C(220000000), /* /soc@0/gpu@3d00000/opp-table/opp-220000000 @ 0xbd3c (dts line 2538) */
    UINT64_C(295000000), /* /soc@0/gpu@3d00000/opp-table/opp-295000000 @ 0xbcf0 (dts line 2532) */
    UINT64_C(348000000), /* /soc@0/gpu@3d00000/opp-table/opp-348000000 @ 0xbca4 (dts line 2526) */
    UINT64_C(401000000), /* /soc@0/gpu@3d00000/opp-table/opp-401000000 @ 0xbc58 (dts line 2520) */
    UINT64_C(475000000), /* /soc@0/gpu@3d00000/opp-table/opp-475000000 @ 0xbc0c (dts line 2514) */
    UINT64_C(550000000), /* /soc@0/gpu@3d00000/opp-table/opp-550000000 @ 0xbbc0 (dts line 2508) */
    UINT64_C(615000000), /* /soc@0/gpu@3d00000/opp-table/opp-615000000 @ 0xbb74 (dts line 2502) */
    UINT64_C(680000000), /* /soc@0/gpu@3d00000/opp-table/opp-680000000 @ 0xbb28 (dts line 2496) */
};
static const uint32_t nuwa_gpu_opp_levels[NUWA_GMU_GPU_OPP_COUNT] = {
    0u, /* off sentinel */
    0x34u, /* 220 MHz opp-level @ 0xbd64 */
    0x38u, /* 295 MHz opp-level @ 0xbd18 */
    0x3cu, /* 348 MHz opp-level @ 0xbccc */
    0x40u, /* 401 MHz opp-level @ 0xbc80 */
    0x50u, /* 475 MHz opp-level @ 0xbc34 */
    0x80u, /* 550 MHz opp-level @ 0xbbe8 */
    0x90u, /* 615 MHz opp-level @ 0xbb9c */
    0xc0u, /* 680 MHz opp-level @ 0xbb50 */
};
static const uint32_t nuwa_gpu_opp_peak_kbps[NUWA_GMU_GPU_OPP_COUNT] = {
    0u, /* off sentinel */
    0x209a8eu, /* 220 MHz opp-peak-kBps (2136718) @ 0xbd74 */
    0x5caf6au, /* 295 MHz opp-peak-kBps (6074218) @ 0xbd28 */
    0x5caf6au, /* 348 MHz opp-peak-kBps (6074218) @ 0xbcdc */
    0x5caf6au, /* 401 MHz opp-peak-kBps (6074218) @ 0xbc90 */
    0x5caf6au, /* 475 MHz opp-peak-kBps (6074218) @ 0xbc44 */
    0xa3140cu, /* 550 MHz opp-peak-kBps (10687500) @ 0xbbf8 */
    0xbdf5c2u, /* 615 MHz opp-peak-kBps (12449218) @ 0xbbac */
    0xfbc520u, /* 680 MHz opp-peak-kBps (16500000) @ 0xbb60 */
};
static const uint32_t nuwa_gpu_bw_kbps[NUWA_GMU_BW_COUNT] = {
    0u, /* off sentinel (a6xx_gmu.c:1922) */
    2136718u, /* 0x209a8e */
    6074218u, /* 0x5caf6a */
    10687500u, /* 0xa3140c */
    12449218u, /* 0xbdf5c2 */
    16500000u, /* 0xfbc520 */
};
static const unsigned nuwa_gpu_opp_bw_index[NUWA_GMU_GPU_OPP_COUNT] = { 0u, 1u, 2u, 2u, 2u, 2u, 3u, 4u, 5u };

/* /soc@0/gmu@3d6a000/opp-table @ 0xbf54 (dts line 2561) */
static const uint64_t nuwa_gmu_opp_hz[NUWA_GMU_CX_OPP_COUNT] = {
    UINT64_C(0), /* off sentinel */
    UINT64_C(200000000), /* /soc@0/gmu@3d6a000/opp-table/opp-200000000 @ 0xbfd0 (dts line 2570) */
    UINT64_C(500000000), /* /soc@0/gmu@3d6a000/opp-table/opp-500000000 @ 0xbf94 (dts line 2565) */
};
static const uint32_t nuwa_gmu_opp_levels[NUWA_GMU_CX_OPP_COUNT] = {
    0u, /* off sentinel */
    0x40u, /* 200 MHz opp-level @ 0xbff8 */
    0x80u, /* 500 MHz opp-level @ 0xbfbc */
};

/* Pinned a6xx_catalog.c (0x43050a01) .bcms policy */
#define NUWA_GMU_BCM_SH0_BUSWIDTH 16u
#define NUWA_GMU_BCM_SH0_FIXED 0u
#define NUWA_GMU_BCM_SH0_PERFMODE 0u
#define NUWA_GMU_BCM_SH0_PERFMODE_KBPS 0u
#define NUWA_GMU_BCM_MC0_BUSWIDTH 4u
#define NUWA_GMU_BCM_MC0_FIXED 0u
#define NUWA_GMU_BCM_MC0_PERFMODE 0u
#define NUWA_GMU_BCM_MC0_PERFMODE_KBPS 0u
#define NUWA_GMU_BCM_ACV_BUSWIDTH 0u
#define NUWA_GMU_BCM_ACV_FIXED 1u
#define NUWA_GMU_BCM_ACV_PERFMODE 8u
#define NUWA_GMU_BCM_ACV_PERFMODE_KBPS 16500000u

/* UNKNOWN offline (must come from live AOP cmd-db at 0x81c60000 / board qualification; never guessed):
 * - nuwa runtime cmd-db version word
 * - gmxc_present (0 vs 1) and gfx.lvl / mx.lvl / cx.lvl / gmxc.lvl aux byte spans
 * - SH0 / MC0 / ACV / CN0 cmd-db resource addresses and BCM unit/width/vcd aux tuples
 * - enable_ifpc / enable_acd board runtime policy flags */
#define NUWA_GMU_RUNTIME_CMD_DB_UNKNOWN 1
#endif

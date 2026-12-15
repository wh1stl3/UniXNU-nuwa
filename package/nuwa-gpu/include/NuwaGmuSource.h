/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Generated offline by UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py.
 * DTB: /mnt/d/Code/PortingiOS/nuwa/uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb (sha256=a7931407f09bf3d7aba4956ce92f7ef8d33b239c82e16af6c2c779bb78a97bd9)
 * DTS: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/sm8550-xiaomi-nuwa.dts (sha256=b1e8c21813f70e9fe8205309e4bafd24bf1204c2fb1afba0219e19753d9b2f37)
 * Recovery FDT doc: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md
 * Do not edit by hand; values marked UNKNOWN must be qualified on device. */

#ifndef NUWA_GMU_SOURCE_H
#define NUWA_GMU_SOURCE_H
#include <stddef.h>
#include <stdint.h>

enum { NuwaGmuCore = 0, NuwaGmuRscc = 1, NuwaGmuPdc = 2, NuwaGmuGpu = 3, NuwaGmuCxMisc = 4, NuwaGmuWindows = 5 };

/* /soc@0/gpu@3d00000 @ 0xb924 (dts line 2473) compatible="qcom,adreno-43050a01, qcom,adreno" */
#define NUWA_GMU_CHIP_ID UINT32_C(0x43050a01)
/* Pinned a6xx_catalog.c (0x43050a01) .gmu_chipid */
#define NUWA_GMU_FW_CHIP_ID UINT32_C(0x07020100)
/* Pinned qcom/gmu_gen70200.bin (matches nuwa vendor_a:/firmware/gmu_gen70200.bin sha256=1a2a419c39046d3141fc5fed5aa7f971de2db40cc7a1d89693c3e26fad64dd98) */
#define NUWA_GMU_FIRMWARE_BYTES 66844u
static const uint8_t nuwa_gmu_firmware_sha256[32] = { 0x1a,0x2a,0x41,0x9c,0x39,0x04,0x6d,0x31,0x41,0xfc,0x5f,0xed,0x5a,0xa7,0xf9,0x71,0xde,0x2d,0xb4,0x0c,0xc7,0xa1,0xd8,0x96,0x93,0xc3,0xe2,0x6f,0xad,0x64,0xdd,0x98 };

/* /soc@0/gmu@3d6a000 reg[0] ("gmu") minus /soc@0/gpu@3d00000 reg[0] ("kgsl_3d0_reg_memory"): 0x3d6a000 - 0x3d00000 */
#define NUWA_GMU_CORE_GPU_DELTA 0x6a000u
/* Pinned a6xx_gmu.c:1066-1072 + a6xx_gmu.xml bitfields */
#define NUWA_GMU_AO_FATAL_MASK UINT32_C(0x00000029)
#define NUWA_GMU_CM3_FATAL_MASK UINT32_C(0x00800000)

static const uint64_t nuwa_gmu_window_physical[NuwaGmuWindows] = {
    UINT64_C(0x03d6a000), /* /soc@0/gmu@3d6a000 reg[0] "gmu" @ prop 0xbdd4 */
    UINT64_C(0x03d50000), /* /soc@0/gmu@3d6a000 reg[1] "rscc" @ prop 0xbdd4 */
    UINT64_C(0x0b280000), /* /soc@0/gmu@3d6a000 reg[2] "gmu_pdc" @ prop 0xbdd4 */
    UINT64_C(0x03d00000), /* /soc@0/gpu@3d00000 reg[0] "kgsl_3d0_reg_memory" @ prop 0xb964 */
    UINT64_C(0x03d9e000), /* /soc@0/gpu@3d00000 reg[1] "cx_mem" @ prop 0xb964 */
};
static const size_t nuwa_gmu_window_bytes[NuwaGmuWindows] = {
    0x35000u, /* /soc@0/gmu@3d6a000 reg[0] "gmu" */
    0x10000u, /* /soc@0/gmu@3d6a000 reg[1] "rscc" */
    0x10000u, /* /soc@0/gmu@3d6a000 reg[2] "gmu_pdc" */
    0x40000u, /* /soc@0/gpu@3d00000 reg[0] "kgsl_3d0_reg_memory" */
    0x1000u, /* /soc@0/gpu@3d00000 reg[1] "cx_mem" */
};

/* Dword register offsets from pinned a6xx_gmu.xml and a6xx.xml */
#define REG_GMU_AO_HOST_INTERRUPT_STATUS 0x23b05u /* a6xx_gmu.xml */
#define REG_GMU_GMU2HOST_INTR_INFO 0x1f992u /* a6xx_gmu.xml */
#define REG_GMU_HOST2GMU_INTR_SET 0x1f994u /* a6xx_gmu.xml */
#define REG_GMU_CM3_SYSRESET 0x1f800u /* a6xx_gmu.xml */
#define REG_RSCC_SEQ_BUSY_DRV0 0x00101u /* a6xx_gmu.xml */
#define REG_GMU_HFI_CTRL_STATUS 0x1f980u /* a6xx_gmu.xml */
#define REG_GPU_GMU_CX_GMU_CX_FALNEXT_INTF 0x1f8f1u /* a6xx_gmu.xml (A6XX used by a6xx_gmu.c for A7xx) */
#define REG_GPU_GMU_CX_GMU_CX_FAL_INTF 0x1f8f0u /* a6xx_gmu.xml (A6XX used by a6xx_gmu.c for A7xx) */
#define REG_GMU_CM3_ITCM_START 0x1b400u /* a6xx_gmu.xml */
#define REG_GMU_CM3_DTCM_START 0x1c400u /* a6xx_gmu.xml */
#define REG_GMU_CM3_FW_INIT_RESULT 0x1f81cu /* a6xx_gmu.xml */
#define REG_GMU_CM3_BOOT_CONFIG 0x1f801u /* a6xx_gmu.xml */
#define REG_GMU_HFI_QTBL_ADDR 0x1f985u /* a6xx_gmu.xml */
#define REG_GMU_HFI_QTBL_INFO 0x1f984u /* a6xx_gmu.xml */
#define REG_GMU_AHB_FENCE_RANGE_0 0x23b11u /* a6xx_gmu.xml */
#define REG_GMU_CM3_CFG 0x1f82du /* a6xx_gmu.xml */
#define REG_GMU_GENERAL_10 0x1f9cfu /* a6xx_gmu.xml (A7XX) */
#define REG_GMU_GENERAL_8 0x1f9cdu /* a6xx_gmu.xml (A7XX) */
#define REG_GMU_SYS_BUS_CONFIG 0x1f40fu /* a6xx_gmu.xml */
#define REG_GMU_ICACHE_CONFIG 0x1f400u /* a6xx_gmu.xml */
#define REG_GMU_DCACHE_CONFIG 0x1f401u /* a6xx_gmu.xml */
#define REG_GMU_GENERAL_9 0x1f9ceu /* a6xx_gmu.xml (A7XX) */
#define REG_GMU_HFI_CTRL_INIT 0x1f986u /* a6xx_gmu.xml */
#define REG_CX_MISC_TCM_RET_CNTL 0x00039u /* a6xx.xml A6XX_CX_MISC (A7XX-) */
#define REG_GBIF_QSB_SIDE0 0x03c03u /* a6xx.xml */

typedef struct { unsigned window; size_t byte_offset; uint32_t value; } NuwaGmuSetupWrite;
#define NUWA_GMU_RSC_SETUP_COUNT 19u
static const NuwaGmuSetupWrite nuwa_gmu_rsc_setup[NUWA_GMU_RSC_SETUP_COUNT] = {
    { NuwaGmuRscc, 0x0010u, UINT32_C(0x01000000) }, /* a6xx_gmu.c:704 GPU_RSCC_RSC_STATUS0_DRV0 = BIT(24) */
    { NuwaGmuRscc, 0x002cu, UINT32_C(0x00000001) }, /* a6xx_gmu.c:707 RSCC_PDC_SLAVE_ID_DRV0 = 1 */
    { NuwaGmuRscc, 0x0038u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:708 RSCC_HIDDEN_TCS_CMD0_DATA = 0 */
    { NuwaGmuRscc, 0x0034u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:709 RSCC_HIDDEN_TCS_CMD0_ADDR = 0 */
    { NuwaGmuRscc, 0x0040u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:710 RSCC_HIDDEN_TCS_CMD0_DATA+2 = 0 */
    { NuwaGmuRscc, 0x003cu, UINT32_C(0x00000000) }, /* a6xx_gmu.c:711 RSCC_HIDDEN_TCS_CMD0_ADDR+2 = 0 */
    { NuwaGmuRscc, 0x0048u, UINT32_C(0x80000021) }, /* a6xx_gmu.c:712-713 RSCC_HIDDEN_TCS_CMD0_DATA+4 = 0x80000021 (A740) */
    { NuwaGmuRscc, 0x0044u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:714 RSCC_HIDDEN_TCS_CMD0_ADDR+4 = 0 */
    { NuwaGmuRscc, 0x0400u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:715 RSCC_OVERRIDE_START_ADDR = 0 */
    { NuwaGmuRscc, 0x0020u, UINT32_C(0x00004520) }, /* a6xx_gmu.c:716 RSCC_PDC_SEQ_START_ADDR = 0x4520 */
    { NuwaGmuRscc, 0x0024u, UINT32_C(0x00004510) }, /* a6xx_gmu.c:717 RSCC_PDC_MATCH_VALUE_LO = 0x4510 */
    { NuwaGmuRscc, 0x0028u, UINT32_C(0x00004514) }, /* a6xx_gmu.c:718 RSCC_PDC_MATCH_VALUE_HI = 0x4514 */
    { NuwaGmuRscc, 0x0550u, UINT32_C(0xeaaae5a0) }, /* a6xx_gmu.c:727 RSCC_SEQ_MEM_0_DRV0_A740+0 */
    { NuwaGmuRscc, 0x0554u, UINT32_C(0xe1a1ebab) }, /* a6xx_gmu.c:728 RSCC_SEQ_MEM_0_DRV0_A740+1 */
    { NuwaGmuRscc, 0x0558u, UINT32_C(0xa2e0a581) }, /* a6xx_gmu.c:729 RSCC_SEQ_MEM_0_DRV0_A740+2 */
    { NuwaGmuRscc, 0x055cu, UINT32_C(0xecac82e2) }, /* a6xx_gmu.c:730 RSCC_SEQ_MEM_0_DRV0_A740+3 */
    { NuwaGmuRscc, 0x0560u, UINT32_C(0x0020edad) }, /* a6xx_gmu.c:731 RSCC_SEQ_MEM_0_DRV0_A740+4 */
    { NuwaGmuPdc, 0x4520u, UINT32_C(0x00000000) }, /* a6xx_gmu.c:785 PDC_GPU_SEQ_START_ADDR = 0 (pdc_in_aop=true) */
    { NuwaGmuPdc, 0x4500u, UINT32_C(0x80000001) }, /* a6xx_gmu.c:786 PDC_GPU_ENABLE_PDC = 0x80000001 */
};

/* UNKNOWN / runtime-pending items for GMU bring-up:
 * - Boot-time clock rates / CX & GX domain states / thermal & AOP readiness.
 * - ZAP shader runtime load into gpu-micro-code-region@9b09a000 (size 0x2000;
 *   /soc@0/gpu@3d00000/zap-shader firmware-name="qcom/sm8550/nuwa/a740_zap.mbn",
 *   memory-region=/reserved-memory/gpu-micro-code-region@9b09a000 @ 0x37a0). */

#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES
#define SHENG_GMU_CHIP_ID NUWA_GMU_CHIP_ID
#define SHENG_GMU_FW_CHIP_ID NUWA_GMU_FW_CHIP_ID
#define SHENG_GMU_FIRMWARE_BYTES NUWA_GMU_FIRMWARE_BYTES
#define sheng_gmu_firmware_sha256 nuwa_gmu_firmware_sha256
#define SHENG_GMU_CORE_GPU_DELTA NUWA_GMU_CORE_GPU_DELTA
#define SHENG_GMU_AO_FATAL_MASK NUWA_GMU_AO_FATAL_MASK
#define SHENG_GMU_CM3_FATAL_MASK NUWA_GMU_CM3_FATAL_MASK
#define sheng_gmu_window_physical nuwa_gmu_window_physical
#define sheng_gmu_window_bytes nuwa_gmu_window_bytes
typedef NuwaGmuSetupWrite ShengGmuSetupWrite;
#define SHENG_GMU_RSC_SETUP_COUNT NUWA_GMU_RSC_SETUP_COUNT
#define sheng_gmu_rsc_setup nuwa_gmu_rsc_setup
#endif
#endif

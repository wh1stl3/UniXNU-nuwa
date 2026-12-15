/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Generated offline by UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py.
 * DTB: /mnt/d/Code/PortingiOS/nuwa/uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb (sha256=a7931407f09bf3d7aba4956ce92f7ef8d33b239c82e16af6c2c779bb78a97bd9)
 * DTS: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/sm8550-xiaomi-nuwa.dts (sha256=b1e8c21813f70e9fe8205309e4bafd24bf1204c2fb1afba0219e19753d9b2f37)
 * Recovery FDT doc: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md
 * Do not edit by hand; values marked UNKNOWN must be qualified on device. */

#ifndef NUWA_GPU_SMMU_SOURCE_H
#define NUWA_GPU_SMMU_SOURCE_H
#include <stddef.h>
#include <stdint.h>

/* /soc@0/iommu@3da0000 @ 0xc100 (dts line 2588), prop reg @ 0xc160 */
#define NUWA_GPU_SMMU_BASE UINT64_C(0x03da0000)
#define NUWA_GPU_SMMU_BYTES 0x40000u
#define NUWA_GPU_SMMU_DMA_COHERENT 1u /* /soc@0/iommu@3da0000/dma-coherent */
#define NUWA_GPU_SMMU_GLOBAL_INTERRUPTS 1u /* #global-interrupts */
#define NUWA_GPU_SMMU_INTERRUPTS_COUNT 26u /* /soc@0/iommu@3da0000/interrupts */

/* /soc@0/gpu@3d00000 iommus @ 0xb9e8; corroborated by recovery FDT gfx3d_user=0, gfx3d_lpac=1 */
#define NUWA_GPU_SMMU_GPU_STREAMS 2u
static const unsigned nuwa_gpu_smmu_sids[NUWA_GPU_SMMU_GPU_STREAMS] = { 0u, 1u };
/* /soc@0/gmu@3d6a000 iommus @ 0xbf0c */
#define NUWA_GPU_SMMU_GMU_SID 5u

/* UNKNOWN offline:
 * - Which SMMU context banks and SMR slots are free vs occupied by TZ/hyp/UEFI on nuwa.
 * - Whether recovery-FDT gfx3d_secure (SID 0x2) or usecase5_kgsl (SID 0x7) need fault/isolation.
 *   (ShengGpuSmmu.c requires bank=0 for GPU and nonzero bank for GMU.) */
#define NUWA_GPU_SMMU_FREE_SLOTS_UNKNOWN 1

#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES
#define SHENG_GPU_SMMU_BASE NUWA_GPU_SMMU_BASE
#define SHENG_GPU_SMMU_BYTES NUWA_GPU_SMMU_BYTES
#define SHENG_GPU_SMMU_GPU_STREAMS NUWA_GPU_SMMU_GPU_STREAMS
#define sheng_gpu_smmu_sids nuwa_gpu_smmu_sids
#define SHENG_GPU_SMMU_GMU_SID NUWA_GPU_SMMU_GMU_SID
#endif
#endif

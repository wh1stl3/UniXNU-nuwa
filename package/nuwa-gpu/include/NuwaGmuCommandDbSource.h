/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Generated offline by UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py.
 * DTB: /mnt/d/Code/PortingiOS/nuwa/uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb (sha256=a7931407f09bf3d7aba4956ce92f7ef8d33b239c82e16af6c2c779bb78a97bd9)
 * DTS: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/sm8550-xiaomi-nuwa.dts (sha256=b1e8c21813f70e9fe8205309e4bafd24bf1204c2fb1afba0219e19753d9b2f37)
 * Recovery FDT doc: /mnt/d/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md
 * Do not edit by hand; values marked UNKNOWN must be qualified on device. */

#ifndef NUWA_GMU_COMMAND_DB_SOURCE_H
#define NUWA_GMU_COMMAND_DB_SOURCE_H
#include <stddef.h>
#include <stdint.h>

/* /reserved-memory/aop-cmd-db-region@81c60000 @ 0x3494 (dts line 923), prop reg @ 0x34cc */
#define NUWA_GMU_COMMAND_DB_BASE UINT64_C(0x81c60000)
#define NUWA_GMU_COMMAND_DB_BYTES 0x20000u
/* Pinned drivers/soc/qcom/cmd-db.c:101 CMD_DB_MAGIC {0xdb, 0x30, 0x03, 0x0c} */
#define NUWA_GMU_COMMAND_DB_MAGIC UINT32_C(0x0c0330db)

/* Qualified on <nuwa-serial> via nuwa-gpu-probe=1 (2026-12-15):
 * GPU3 cmdb v=1 m=c0330db db=0 vs=0 gx=0
 * GPU4 lvl g=32/1b0 m=32/1e0 c=32/1e0 x=0/0
 * GPU7 bcm SH0=50004(8) MC0=50000(8) ACV=50068(8) CN0=50038 opp=9/3 bw=6 */
#define NUWA_GMU_COMMAND_DB_EXPECTED_VERSION_KNOWN 1
#define NUWA_GMU_COMMAND_DB_EXPECTED_VERSION UINT32_C(1)

#ifdef NUWA_PROVIDE_SHENG_PLATFORM_ALIASES
#define SHENG_GMU_COMMAND_DB_BASE NUWA_GMU_COMMAND_DB_BASE
#define SHENG_GMU_COMMAND_DB_BYTES NUWA_GMU_COMMAND_DB_BYTES
#define SHENG_GMU_COMMAND_DB_EXPECTED_VERSION NUWA_GMU_COMMAND_DB_EXPECTED_VERSION
#endif
#endif

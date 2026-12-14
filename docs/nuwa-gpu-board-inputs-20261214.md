# nuwa GPU 板级输入离线采集与派生记录（2026-12-14）

> **状态**：`self-checked, offline only`（纯离线提取、校验、FDT/XML 派生与静态交叉编译检查；无设备访问、无真机供电/时钟/SMMU/GMU/ZAP 运行验证）。

## 1. 固件输入与校验（Hashes & Provenance）

| 固件文件 | 字节数 | SHA-256 | 来源 | 说明 |
|---|---:|---|---|---|
| `qcom/sm8550/nuwa/a740_zap.mbn` | `12088` | `82270518ff11be7803bf50435860d455a52ebec9516b25dee6e83cf3304dd275` | `/mnt/d/AndroidPhoneStuff/nuwa-ota_full-OS4.0.0.44.WMBCNXM-user-17.0-993f2cc195.zip` (`6,868,092,463` B) → `super.zst` (`6,570,125,980` B, CRC32 `0x19076c3a`) → LP 分区 `odm_a` (`physical_start=1048576`, `1,529,835,520` B, EROFS) → `/firmware/a740_zap.mbn` | 核对 `odm_a:/etc/build.prop` 为 `ro.product.odm.device=nuwa`、`ro.product.odm.model=2210132C`、`Xiaomi/nuwa/nuwa:13/TKQ1.221114.001/OS4.0.0.44.WMBCNXM:user/release-keys`；ELF32 `machine=0xa4`, 3 PHDRs（含 Xiaomi 产线签名链 `Generated Xiaomi Root CA1` / `General Use for Xiaomi Secureboot1` / `Xiaomi third-level cert`）。 |
| `qcom/a740_sqe.fw`（上游 pin） | `75380` | `6d38046654333a6a5a4ee77ab67abc24e3c0c5c68237513afe98e94da8fc9fcc` | `ianchb/sheng-firmware` (`tree_sha=2c1e2729a085c7f0470c855d236e49455c4601f0`, `git_blob_sha1=ac5758bb97c70c0d8d401cd46530456ff9eb3607`) | 由 [fetch-nuwa-adreno-inputs.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/fetch-nuwa-adreno-inputs.py) 按 [nuwa-adreno-inputs.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/data/nuwa-adreno-inputs.json) 语义拉取并校验；`vendor_a:/firmware/a740_sqe.fw` 另有较新版 `76724` B（`96fee336424b139100fc60b5b45a907360e4b3936d7e1d00406b9bd80ca48473`），见第 5 节差异说明。 |
| `qcom/gmu_gen70200.bin`（上游 pin） | `66844` | `1a2a419c39046d3141fc5fed5aa7f971de2db40cc7a1d89693c3e26fad64dd98` | `ianchb/sheng-firmware` (`git_blob_sha1=b78e121bd9cdcf023b41aa34f32b2f9d44a16fba`) | 与 nuwa 原厂 `super.zst` → `vendor_a`（EROFS）→ `/firmware/gmu_gen70200.bin` **逐字节完全一致**（同为 `66844` B、`1a2a419c…`）。 |

### 分区对照观察（`odm_a` vs `vendor_a`）
- `vendor_a` 实测 `ro.product.vendor.device=mivendor`（`mivendor_sm8550_cn` 共享厂商镜像）：`/firmware/` 中**不含** `a740_zap.mbn`，仅含拆分的 `a740_zap.{b00,b01,b02,elf,mdt}`，且其 `a740_zap.b02`（`3896` B, `2d42e8d42d656f165d81924e73bcdc2bb89b60974e2fd2428de9f9443705a639`）携带 Qualcomm 测试根证书（`SECTOOLS SECP384R1 CURVE TEST ROOT` / `General Use Test Key (for testing only)`）。
- `odm_a` 实测 `ro.product.odm.device=nuwa`：`/firmware/` 携带完整单文件 `a740_zap.mbn`（`12088` B, `82270518…`）及配套小米产线签名拆分件（`a740_zap.b02` `1376cc9d…`, `a740_zap.mdt` `609cad31…`）。所有临时分区镜像均未跨机型复用。
- 本地缓存位置：
  - `UniXNU-nuwa/.cache/firmware/nuwa-gpu/qcom/{a740_sqe.fw,gmu_gen70200.bin}` 与 `qcom/sm8550/nuwa/a740_zap.mbn`
  - 副本与提取清单：[zap-extraction-manifest.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/zap-extraction-manifest.json)、[adreno-fetch-report.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/adreno-fetch-report.json)

## 2. 上游参考源码（Pinned Linux / Mesa）

由 [fetch-nuwa-adreno-inputs.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/fetch-nuwa-adreno-inputs.py) 拉取并校验全部 24 个 Linux 文件（`ianchb/sm8550-mainline@42f3b40c702abbc37c3a04c95af008cd283aeaf3`）及 1 个 Mesa 文件（`mesa@85fda3b36405bcaea8bffc64aa4f2651dc90770d`，仅拉取/校验非 foreign-zap 项；总计 `1,199,827` B含两个固件，见 `adreno-fetch-report.json`）。`UniXNU/` 未修改。

## 3. nuwa 设备树硬件资源集（DTB + 恢复 FDT 对照）

派生脚本：[derive-nuwa-gpu-board.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py)
输入：
- `uefi-nuwa/Platforms/Xiaomi/nuwaPkg/FdtBlob/sm8550-xiaomi-nuwa.dtb`（`131,353` B，SHA-256 `a7931407f09bf3d7aba4956ce92f7ef8d33b239c82e16af6c2c779bb78a97bd9`）
- `dtc -I dtb -O dts` 反编译输出：[sm8550-xiaomi-nuwa.dts](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/sm8550-xiaomi-nuwa.dts)（SHA-256 `b1e8c21813f70e9fe8205309e4bafd24bf1204c2fb1afba0219e19753d9b2f37`）
- 捕获恢复 FDT 索引：[nuwa-fdt-resources-20261126.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-fdt-resources-20261126.md)（`fdt.bin` `938,828` B，SHA-256 `febcc784a5d9abca32cf383970c5f72b35f80c45d9d933f8a037329864757571`）
- 完整结构化输出：[nuwa-gpu-board-nodes.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/nuwa-gpu-board-nodes.json)

| 节点 / 区域 | FDT 路径（DTB 节点偏移 / DTS 行） | 关键字段与值 | 恢复 FDT 文档对照 |
|---|---|---|---|
| GPU 核心 | `/soc@0/gpu@3d00000` (`0xb924`, DTS L2473) | `compatible="qcom,adreno-43050a01", "qcom,adreno"` (`chip_id=0x43050a01`); `status="okay"`; `reg`: `kgsl_3d0_reg_memory` `0x3d00000/0x40000`, `cx_mem` `0x3d9e000/0x1000`, `cx_dbgc` `0x3d61000/0x800` (`0xb964`); IRQ SPI `0x12c` (`300`, level high `0x4`, GIC intid `332`, `0xb9d0`); `iommus` SID `0`, `1` (`0xb9e8`); `interconnects` `gem-noc` `<3 7>`, `mc-virt` `<1 7>` (`0xba3c`) | L326–334 `/soc/qcom,kgsl-3d0@3d00000` (`0x3d00000/0x40000`, `0x3d61000/0x800`, `0x3d50000/0x10000`, `0x3d8b000/0x2000`, `0x3d9e000/0x1000` 等 downstream KGSL 窗口；同为 SPI `0x12c`) |
| ZAP Shader | `/soc@0/gpu@3d00000/zap-shader` (`0xba98`, DTS L2487) | `firmware-name="qcom/sm8550/nuwa/a740_zap.mbn"` (`0xbab8`); `memory-region=<0x9c>` (`0xbaa8`) → `/reserved-memory/gpu-micro-code-region@9b09a000` | L335 `/soc/qcom,kgsl-3d0@3d00000/zap-shader` 存在（文档未展开 string 属性） |
| GPU OPP 表 | `/soc@0/gpu@3d00000/opp-table` (`0xbae8`, DTS L2492) | 8 个启用档位（无 `opp-supported-hw`、无 `qcom,opp-acd-level`）：`220` (`0x34`, `0x209a8e`), `295` (`0x38`, `0x5caf6a`), `348` (`0x3c`, `0x5caf6a`), `401` (`0x40`, `0x5caf6a`), `475` (`0x50`, `0x5caf6a`), `550` (`0x80`, `0xa3140c`), `615` (`0x90`, `0xbdf5c2`), `680` MHz (`0xc0`, `0xfbc520` = `16,500,000` kBps) | L343–362 仅记录 downstream `qcom,gpu-pwrlevels-0` (0..8) 与 `-1` (0..7) 节点名，未打印频率/电压数值 |
| GMU 核心 | `/soc@0/gmu@3d6a000` (`0xbd90`, DTS L2546) | `compatible="qcom,adreno-gmu-740.1", "qcom,adreno-gmu"`; `reg`: `gmu` `0x3d6a000/0x35000`, `rscc` `0x3d50000/0x10000`, `gmu_pdc` `0xb280000/0x10000` (`0xbdd4`); IRQs `hfi` SPI `0x130` (`304`, intid `336`), `gmu` SPI `0x131` (`305`, intid `337`, `0xbe30`); `iommus` SID `5` (`0xbf0c`); `qcom,qmp=<0x9e>` (`power-management@c300000`); GMU OPP 表 (`0xbf54`): `200` MHz (`0x40`), `500` MHz (`0x80`) | recovery 表无独立 `gmu@3d6a000` 节点（downstream KGSL 将 `0x3d50000/0x10000` 等合并在 `qcom,kgsl-3d0@3d00000` 下） |
| GPUCC | `/soc@0/clock-controller@3d90000` (`0xc014`, DTS L2577) | `compatible="qcom,sm8550-gpucc"`; `reg` `0x3d90000/0xa000` (`0xc054`); `clocks` `bi-tcxo-div2` + `gcc` `0x1e, 0x1f` (`0xc070`); `power-domains` `rpmhpd` `0, 8, 3, 10` (`0xc090`) | L103–109 `/soc/clock-controller@3d90000` (`0x3d90000/0xa000`, 同接 `gcc` `0x1e, 0x1f` 与 RPMh rails) |
| KGSL-SMMU | `/soc@0/iommu@3da0000` (`0xc100`, DTS L2588) | `compatible="qcom,sm8550-smmu-500", "qcom,adreno-smmu", "qcom,smmu-500", "arm,mmu-500"`; `reg` `0x3da0000/0x40000` (`0xc160`); `#iommu-cells=2`, `#global-interrupts=1`, `dma-coherent`; 26 个中断（global `0x2a1` + 25 context bank SPIs） | L367–401 `/soc/kgsl-smmu@3da0000` (`0x3da0000/0x40000`, `0x3de6000/0x40`, 同 26 个中断)；L656–663 `gfx3d_user=0x0`, `gfx3d_lpac=0x1`, `gfx3d_secure=0x2`；L405–408 `usecase5_kgsl=0x7` |
| GPU 微码保留区 | `/reserved-memory/gpu-micro-code-region@9b09a000` (`0x37a0`, DTS L974) | `reg` `0x9b09a000/0x2000` (`8,192` B, `no-map`, `phandle=0x9c`, `0x37c4`) | L14 `/reserved-memory/gpu_micro_code_region@9b09a000` (`0x9b09a000/0x2000`) 一致 |
| AOP CMD-DB 保留区 | `/reserved-memory/aop-cmd-db-region@81c60000` (`0x3494`, DTS L923) | `compatible="qcom,cmd-db"`; `reg` `0x81c60000/0x20000` (`131,072` B, `no-map`, `0x34cc`) | recovery 文档正则未匹配该节点故未列出；DTB 明确给出 |

## 4. 候选板级头文件（`Nuwa*Source.h`）与编译自检

由 [derive-nuwa-gpu-board.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/derive-nuwa-gpu-board.py) 在 `out/gpu-inputs-20261214/` 生成以下 4 个候选头文件（对标 `UniXNU-sm8550-common/kits/Sm8550Platform/` 与 `sheng` 规范）：
1. [NuwaGmuSource.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/NuwaGmuSource.h)（对标 `ShengGmuSource.h`）：5 个 GMU/GPU MMIO 窗口、`CORE_GPU_DELTA = 0x6a000`、`CHIP_ID = 0x43050a01`、`FW_CHIP_ID = 0x07020100`、`AO_FATAL_MASK = 0x29`、`CM3_FATAL_MASK = 0x800000`、pinned `gmu_gen70200.bin` 长度/SHA-256、25 个来自 `a6xx_gmu.xml`/`a6xx.xml` 的寄存器字偏移、以及由 `a6xx_gmu_rpmh_init` 派生的 19 条 A740 RSC/PDC 初始化写序列。
2. [NuwaGmuVotesSource.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/NuwaGmuVotesSource.h)（对标 `ShengGmuVotesSource.h`）：9 项 GPU OPP 表（`0` + `220..680` MHz）、6 项去重升序 DDR 带宽表（`0` + `2136718..16500000` kBps）及 OPP→BW 映射 `{0,1,2,2,2,2,3,4,5}`、3 项 GMU OPP 表（`0, 200, 500` MHz）、以及 `a6xx_catalog.c` (`0x43050a01`) 的 `SH0`/`MC0`/`ACV` BCM 策略。
3. [NuwaGmuCommandDbSource.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/NuwaGmuCommandDbSource.h)（对标 `ShengGmuCommandDbSource.h`）：`BASE = 0x81c60000`、`BYTES = 0x20000`、`MAGIC = 0x0c0330db`（`expected_version` 显式标为未知）。
4. [NuwaGpuSmmuSource.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214/NuwaGpuSmmuSource.h)（对标 `ShengGpuSmmuSource.h`）：`BASE = 0x03da0000`、`BYTES = 0x40000`、`GPU_STREAMS = 2`（SIDs `0, 1`）、`GMU_SID = 5`、`dma-coherent = 1`。

### 离线编译与边界自检（`self-checked`）
- 在 `out/gpu-inputs-20261214/scratch/compile_verify.sh` 中通过薄别名头文件（不修改 `UniXNU` 或 `UniXNU-sm8550-common`）：
  - `clang --target=aarch64-unknown-linux-gnu -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only` 无警告编译通过 `ShengGmu.c`、`ShengGmuCommandDb.c`、`ShengGpuSmmu.c`。
  - `aarch64-linux-gnu-gcc`（需对 `ShengGpuSmmu.c` 既有单行 `if` 风格加 `-Wno-misleading-indentation`）编译通过全部 13 个 `Sm8550Platform` + `AdrenoFirmware` + `ArmSmmu4K` 单元。
  - `gcc -fsanitize=address,undefined` 运行 `verify_nuwa_headers` 通过：确认所有 `REG_*` 与 `nuwa_gmu_rsc_setup[19]` 偏移均落在对应窗口边界内、GPU/GMU OPP 与 BW 表严格递增且映射自洽、`AdrenoFirmwarePlanGmu` 对 `gmu_gen70200.bin` 解析出 exact 15 个块。

## 5. 未闭合项与显式 UNKNOWN（Open Gaps）

1. **AOP `cmd-db` 运行时内存内容（`0x81c60000`, `0x20000` B）**：离线未知，禁止猜测。需要实机或可信引导抓取以确认 `expected_version`、`gmxc_present`（`0` 或 `1`）、`gfx.lvl`/`mx.lvl`/`cx.lvl`/`gmxc.lvl` 辅助表字节与 `SH0`/`MC0`/`ACV`/`CN0` 资源地址及 BCM `unit`/`width`/`vcd`。
2. **ACD 与 IFPC 板级策略**：`sm8550-xiaomi-nuwa.dtb` 的全部 GPU OPP 均**缺失** `qcom,opp-acd-level`（故离线 `ACD` 置 `0`）；启用 `ACD`/`IFPC` 前须先验证 AOSS QMP（`power-management@c300000`）握手与板级供电前置条件。
3. **`kgsl-smmu@3da0000` 空闲 Context Bank 与 SMR Slot 分配**：离线未知（`ShengGpuSmmu.c` 要求 GPU 用 bank `0`、GMU 用非零 bank），尚不清楚 TZ/UEFI/hypervisor 是否占用特定 bank/slot，亦待评估恢复 FDT 中 `gfx3d_secure`（SID `0x2`）与测试设备 SID `0x7` 的隔离策略。
4. **`a740_sqe.fw` 版本选择**：已按 pin 拉取 `75,380` B 上游版本（`6d380466…`）；nuwa `vendor_a:/firmware/a740_sqe.fw` 为较新版 `76,724` B（`96fee336…`）。两者均可与 `Adreno740` 在上机阶段对比验证，暂不混用未校验镜像。
5. **GPUCC/RPMh 时钟电源顺序与 ZAP 加载**：`Adreno740` 在 nuwa 上实际启动还缺 GPUCC/RPMh 时钟电压使能（`vdd_cx`/`vdd_mx`/`vdd_mxc`、GDSC）、`a740_zap.mbn` 通过 SCM/PIL 加载进 `gpu-micro-code-region@9b09a000`（`0x2000` B；`a740_zap.mbn` ELF 唯一 `PT_LOAD` 段 `paddr=0x1000, memsz=0x430`，运行时占 `0x1000..0x1430` 可容纳于 `0x2000` 内）以及与 `GopFramebuffer`/iOS 16 `IOGPUFamily`（20H392）的交互联调。

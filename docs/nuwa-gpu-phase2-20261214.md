# nuwa GPU Phase 2：XNU 8796 内核补丁、静态编译与主机审计记录（2026-12-14）

状态：**self-checked, offline only（纯离线补丁验证 + XNU 8796 / iOS 16.0 静态交叉编译 + 主机侧 ASan/UBSan 审计；未独立复核，未修改 `profiles/nuwa/*`、`package/nuwa-*`、`tests/test_nuwa_buildkit.py`、`enuma/`、`UniXNU/`、`buildkit/`，无 `git commit`，无设备连接与上机运行）**。

## 1. 目标与边界

- **目标内核与 ABI**：XNU `8796.141.3`（`/mnt/d/Code/PortingiOS/nuwa/offline-sources/xnu-1b191cb5`），`arm64`（`ARM64` subtype `0`，`-target arm64-apple-ios16.0`，`LC_BUILD_VERSION` platform `2` minos `16.0`），基于 Phase 1 产出的 [Nuwa*Source.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-inputs-20261214) 与 Phase 0 产出的 [nuwa-iogpu-abi-20261214/report.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/nuwa-iogpu-abi-20261214/report.json)（`IOAcceleratorES` 136 B / 168 vtable slots / 0 operational overrides）。
- **现有内核/头文件基准**：只读使用已生成的 [out/current/headers-0.bin](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/current/headers-0.bin) 与 [out/current/xnu-objects-0.bin](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/current/xnu-objects-0.bin)（未重建或改写 `out/current/`）。因 `8796-task-get-gpu-role.patch` 尚未并入 `profiles/nuwa/headers.py`，Phase 2 静态编译通过 [out/gpu-phase2-20261214/include/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/include) 叠加补丁后的 `kern/task.h`、`sys/resource_private.h` 及 `Sheng*Source.h`→`Nuwa*Source.h` 兼容层。

## 2. XNU 8796 GPU 内核补丁（`patches/gpu/xnu/`）

所有 6 个补丁与 [series](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/series) 均已落地于 [patches/gpu/xnu/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu)：

| 补丁文件 | 作用与 8796 适配要点 | 目标文件 | 字节数 | SHA-256 |
| --- | --- | --- | --- | --- |
| [8796-task-get-gpu-role.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-task-get-gpu-role.patch) | 为 XNU 8796 补全 iOS 17+ `PRIO_DARWIN_GPU_*`（`0x0, 0x3..0x7`，并用 `#ifndef PRIO_DARWIN_GPU_ALLOW` 防重定义）与 `task_get_gpu_role(task_t)` shim（基于 `task_is_gpu_denied` 与 `TASK_POLICY_ROLE`/`TASK_POLICY_DARWIN_BG`）；原型置于 `#ifdef KERNEL_PRIVATE` 使 `installhdrs` `unifdef` 保留至 `Kernel.framework/PrivateHeaders/kern/task.h` | `bsd/sys/resource_private.h`, `osfmk/kern/task.h`, `osfmk/kern/task.c` | 2,677 | `323db64e417f70ffa5dbc8e967be9dd2f0f0c68d6663d8740314066b70301a98` |
| [8796-offline-native-gpu-broker.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-offline-native-gpu-broker.patch) | 移植 `offline-native-gpu-broker.patch`：`#if CONFIG_DTRACE` 后按 `XNU_NATIVE_OFFLINE_GPU` 调用 `native_offline_gpu_publish()` | `bsd/kern/bsd_init.c` | 442 | `89c956c7bf43228bcae8fd8b25c0550b119248a4506caea7dc2c4dd4dc92360f` |
| [8796-zzw-native-adreno-sandbox-grant.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-zzw-native-adreno-sandbox-grant.patch) | 移植 `zzw-native-adreno-sandbox-grant.patch`：`is_io_service_open_extended` 按服务属性 `NativeSandboxGrantProcess` 放行 `mac_iokit_check_open_service`、`mac_iokit_check_open` 与 `io_filter_resolver` | `iokit/Kernel/IOUserClient.cpp` | 2,553 | `3d141934f4f70f4f47b6ce0f7d227a150c6016d6a86852dd454aadd3d429018e` |
| [8796-zzwb-native-sandbox-grant-set-properties.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-zzwb-native-sandbox-grant-set-properties.patch) | 移植 `zzwb-native-sandbox-grant-set-properties.patch`：`is_io_registry_entry_set_properties` 对 `native_sandbox_grant` 服务豁免 `mac_iokit_check_set_properties` | `iokit/Kernel/IOUserClient.cpp` | 977 | `826127bbc6a81c25e20e5d4c2436787f0e106538da6d1e99aa6ee6a14a97b6b2` |
| [8796-zzy-native-gpu-addon-mount.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-zzy-native-gpu-addon-mount.patch) | 移植 `zzy-native-gpu-addon-mount.patch`：lower 可见性校验改为 `/System/Library/Extensions/AGXMetalA11.bundle`（替换 `AGXMetalA10.bundle`），**移除** `native_gpu_addon3_*` 与 iPadOS 17 壁纸挂载；接受 `nuwa-gpu-addon=1` 或 `sheng-gpu-addon=1`；定义置于 `create_unix_stack` 前，调用置于 `#endif /* CONFIG_MEMORYSTATUS */` 后（在 `SystemOS`/`Data` 挂载与 `launchd` exec 之间），与 `OPT_IN_PATCHES` 零冲突 | `bsd/kern/kern_exec.c`, `bsd/miscfs/bindfs/{bind_vfsops.c,bind_vnops.c,bindfs.h}` | 14,524 | `b1198e469a81106f415c35b0d1c43eea98cbcb43aa565de5256c93da99ae3061` |
| [8796-zzyc-owner-skip-launch-constraints.patch](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/8796-zzyc-owner-skip-launch-constraints.patch) | 移植 `zzyc-owner-skip-launch-constraints.patch`：`mac_proc_check_launch_constraints` 在 `nuwa-no-lc!=0` 或 `sheng-no-lc!=0` 时返回 `0` | `security/mac_process.c` | 1,264 | `5431390c2a7dd22f1edb5a19b6f7c70c3a9137a6398682a6ad6f74e5bfc2db4a` |
| [series](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/patches/gpu/xnu/series) | 补丁应用顺序清单 | — | 309 | `1b21d87a744b722865c959a71ae7a68b4711e40991883cf921afe1d3934598b8` |

### 2.1 补丁清洁应用与受补 XNU 源码编译验证

- **补丁应用（`patch --batch --forward -p1 --fuzz=0`）**：在完整临时 `xnu-1b191cb5` 复制树上以 `--fuzz=0` 完成两套组合验证，均**零 reject、零 fuzz**：
  1. `patches/xnu/series` → `patches/gpu/xnu/series`：**6/6 PASS**（且 **0 line offset**）。
  2. `patches/xnu/series` → `OPT_IN_PATCHES`（含 `8796-nuwa-systemos-mount.patch` 与 `8796-nuwa-r14-data-mount.patch`）→ `patches/gpu/xnu/series`：**6/6 PASS**（`--fuzz=0`）。
- **受补 XNU 源码编译检查（`/opt/unixnu-linux/llvm/bin/clang-24` 回放 `xnu-objects-0.bin` compile-records，输出于 [xnu-compile-check/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/xnu-compile-check)）**：
  - `bsd/kern/bsd_init.c`（`-DXNU_NATIVE_OFFLINE_GPU=1`）：**PASS**（`bsd_init.o` `172,232` B）。
  - `bsd/kern/kern_exec.c`（`-DXNU_NUWA_SYSTEMOS_MOUNT=1 -DXNU_NUWA_DATA_MOUNT=1 -DXNU_NUWA_EXEC_POLICY_SKIP=1`）：**PASS**（`kern_exec.o` `367,048` B，定义 `_native_gpu_addon2_stage` 等及 `native_gpu_addon_prepare`）。
  - `bsd/miscfs/bindfs/bind_vfsops.c`（`118,760` B）与 `bind_vnops.c`（`84,744` B）：**PASS**（导出 `_native_bindfs_boot_mount`）。
  - `security/mac_process.c`：`PASS`（`223,464` B）。
  - `iokit/Kernel/IOUserClient.cpp`：`PASS`（`676,632` B）。
  - `osfmk/kern/task.c`：因未在临时树运行 MIG（缺构建期生成的 `mach/mach_test_upcall.h`），整文件编译跳过；另从补丁后的 `task.c` 原样提取 `task_get_gpu_role()` 配合补丁后 `task.h` / `resource_private.h` 以 `startup.o.json` 参数通过 `task_get_gpu_role_probe.c`（`56,552` B，导出 `_task_get_gpu_role`）。

## 3. 静态编译与 `IOAcceleratorES` ABI 绑定（`out/gpu-phase2-20261214/`）

所有组件均以 `/opt/unixnu-linux/llvm/bin/clang` / `clang++` 在 `-target arm64-apple-ios16.0 -arch arm64` 下编译并通过 Mach-O 校验（`MH_OBJECT`、`ARM64` subtype `0`、`LC_BUILD_VERSION` iOS `16.0`，驱动与 kit 全部严格 `-Werror` 通过），详情见 [compile-report.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/compile-report.json)（`65,472` B，`sha256=645e161c...`）：

| 组件 / 归档 | 源码范围与选项 | 产物字节 / SHA-256 | 关键校验 |
| --- | --- | --- | --- |
| `Adreno740` Accelerator（[accelerator/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/accelerator)） | `NativeAdrenoAccelerator.cpp`（回放 `IOPlatformExpert.cpo.json` + `-I UniXNU/drivers/AdrenoMetal`）+ `late_transform` + 20H392 绑定汇编 | [libAdreno740Accelerator.late.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/accelerator/libAdreno740Accelerator.late.a)（`214,408` B，`4c6a295332fedf0b4884e2d6ea8c82243529f6b0a1e7bbb169a7c7d62645c68b`） | `IOAcceleratorES` 仅导入预期的 3 项：`__ZN15IOAcceleratorESC2EPK11OSMetaClass`（`0xfffffff005b45228`）、`__ZN15IOAcceleratorESD2Ev`（`0xfffffff005b45268`）、`__ZN15IOAcceleratorES10gMetaClassE`（`0xfffffff006bb6448`，`collection_slide = -0x1000000`）；`late_transform` 保持 `__TEXT,__text` 逐字节不变 |
| `Adreno740` Driver（[adreno740/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno740)） | 全部 29 个驱动 `.cpp`（含 `NativeAdrenoService.cpp`、`NativeAdrenoPublish.cpp`、`NativeAdrenoUserClient.cpp` 等，排除主机单测 `*Test.cpp`）+ 晚变换 Accelerator 与绑定 | [libAdreno740.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno740/libAdreno740.a)（`2,529,944` B，`7835aeac8ffdef7b0d9ff0959ce6ce04ca903223c224636d685b2ff5c29ec338`） | `Adreno740` 内部符号完全闭合；另有独立 `unifdef -DKERNEL=1 -DKERNEL_PRIVATE=1 -UXNU_KERNEL_PRIVATE` 测试证明 `NativeAdrenoUserClient.cpp` 在仅含 `KERNEL_PRIVATE` 的 `PrivateHeaders` 模式下编译通过 |
| `ArmSmmu4K`（[arm-smmu4k/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/arm-smmu4k)） | 8 个 `ArmSmmu4K*.c`（`-std=c11 -O2 -ffreestanding -Wall -Wextra -Werror`） | [libArmSmmu4K.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/arm-smmu4k/libArmSmmu4K.a)（`35,728` B，`6bd7b075cbd11577ddb42f068d5506f8e62ba1f052825d393282d8cbf74b8c1b`） | 另通过 `-mgeneral-regs-only` + `llvm-objdump` 零 SIMD 校验（8/8） |
| `AdrenoPM4`（[adreno-pm4/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno-pm4)） | 5 个 `Adreno*.c`（`-std=c11 -O2 -ffreestanding -Wall -Wextra -Werror`） | [libAdrenoPM4.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno-pm4/libAdrenoPM4.a)（`10,448` B，`e36d472307cca83c20dc08d1617098acb20f0db749dff610ecba78f2cc8e06f1`） | 另通过 `-mgeneral-regs-only` + 零 SIMD 校验（5/5） |
| `AdrenoFirmware`（[adreno-firmware/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno-firmware)） | 4 个 `Adreno*.c`（`-std=c11 -O2 -ffreestanding -Wall -Wextra -Werror`） | [libAdrenoFirmware.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/adreno-firmware/libAdrenoFirmware.a)（`11,800` B，`542eaff7446bf42550cef4841f610d2e625bacb0b53e72a428f676c6403a60b8`） | 另通过 `-mgeneral-regs-only` + 零 SIMD 校验（4/4） |
| `Sm8550Platform`（[sm8550-platform/](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/sm8550-platform)） | `UniXNU-sm8550-common/kits/Sm8550Platform/Sheng{Gmu,GmuCommandDb,GpuSmmu}.c` + `Nuwa*Source.h` 兼容层 | [libSm8550Platform.a](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/sm8550-platform/libSm8550Platform.a)（`15,416` B，`05a5ef381ed30ad346f14264d5437d52b2b22fa87ba65eb0a81bc6f7f395571d`） | 另通过 `-mgeneral-regs-only` + 零 SIMD 校验（3/3） |

### 3.1 五归档合并后的外部符号清单

将上述 5 个归档合并检查未定义符号，共 `282` 个外部导入，其中：
- 标准 XNU/IOKit/libkern KPI、C 运行库符号及 `8796-task-get-gpu-role.patch` 提供的 `_task_get_gpu_role`（strong external）；
- 待后续板级与显示路径补齐/链接的外部符号：
  - `_ShengGmuBuildStartup`（strong external）：对应 `NuwaGmuVotes.c`（因 Phase 1 `NuwaGmuVotesSource.h` 尚标记 `NUWA_GMU_RUNTIME_CMD_DB_UNKNOWN = 1`，需板级实测 cmd-db 后实现）；
  - `_native_gop_handoff_call`、`_native_gop_handoff_memory`（strong external，`NativeAdrenoPublish.cpp`）：需链接 `GopFramebuffer`（或暂行占位桩）方可闭合；
  - `_boot_log_export_put`、`_native_gpu_dcvs`、`_native_pmap_user_mappings`（weak external）。

## 4. `check-adreno-*` 与 `check-smmu4k-*` 主机审计结果

全部审计输入与输出位于 [audits/audit-report.json](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/out/gpu-phase2-20261214/audits/audit-report.json)（`11,972` B，`sha256=efe69edd...`）。固定 Linux 源码（`.cache/adreno-source/`）与固件（`.cache/firmware/nuwa-gpu/qcom/gmu_gen70200.bin`，`sha256=1a2a419c39046d3141fc5fed5aa7f971de2db40cc7a1d89693c3e26fad64dd98`）全部通过 `nuwa-adreno-inputs.json` 校验。因本机为 `x86_64` WSL2（且需 `setarch x86_64 -R` 规避 Linux 6.6 高熵 ASLR 与 Clang 14 ASan 影子内存碰撞），按实际可执行范围划分三类并逐一核实：

### 4.1 主机 ASan+UBSan 完整执行通过（8 个主审计 + 4 个 `AdrenoPM4` 独立单测）

| 审计项 | 状态 | 实测覆盖与关键输出 |
| --- | --- | --- |
| `check-adreno-firmware` | **PASS** | `PASS: actual 15-record GMU plan, all 66844 prefixes and six explicit refusal controls; no partial output`；`AdrenoFirmware.o` iOS16 0 未定义导入 |
| `check-adreno-pm4` | **PASS** | `PASS: 2097152 type-7 pairs, 262144 registers, 127 counts, 12256 single-bit corruptions; transactional stream refusals`；`AdrenoPM4.o` iOS16 0 未定义导入 |
| `AdrenoPM4` `test_constants`（无 `-DMESA_REFERENCE`） | **PASS（无 Mesa oracle）** | `PASS: 9202 direct upload cases, six stages/all 512 offsets, maximum extents, guard and 31 transactional refusals` |
| `AdrenoPM4` `test_raster`（无 `-DMESA_REFERENCE`） | **PASS（无 Mesa oracle）** | `PASS: 114916 raster profiles, 41 transactional refusals` |
| `AdrenoPM4` `test_shader`（无 `-DMESA_REFERENCE`） | **PASS（无 Mesa oracle）** | `PASS: 16644 shader register cases, both full identities and full-register/branch fields; 42 transactional refusals, native-4K view required` |
| `AdrenoPM4` `test_vpc`（无 `-DMESA_REFERENCE`） | **PASS（无 Mesa oracle）** | `PASS: 16597 VPC source-reference profiles, 36 transactional refusals, exact identity and padded location linkage` |
| `check-arm-smmu-4k` | **PASS** | `PASS: native 4K leaves, independent table graph/walk, 2M/1G/512G boundaries, IAS32..48, six OAS widths, transactional refusals` |
| `check-smmu4k-audit` | **PASS** | `1632` physical-graph profiles、`9704` descriptor mutations、`8192` physical read failures |
| `check-smmu4k-permissions` | **PASS** | `544` lower/upper native4K 权限组合与 pinned `io-pgtable-arm.c` oracle 一致 |
| `check-smmu4k-context` | **PASS** | `7344` context images 与 pinned `arm_smmu_lpae_tcr`/`tcr2` oracle 一致，`2805408` one-bit readback refusals，`36720` tolerances |
| `check-smmu4k-streams` | **PASS** | legacy/EXIDS stream attachment/quarantine、`368` I/O failure cases、`32` pre-write refusals（与 pinned `arm-smmu.c` oracle 比对） |
| `check-smmu4k-live` | **PASS** | `3264` mapping profiles、`175` failures、`1024` physical graph mutations；`1632` dual-region profiles / `342` controls；`185` batched transactions；`6` on-demand controls；`15000` sorted alias checks（`trace-pc-guard`）；`clang --analyze` 零诊断 |

### 4.2 AArch64 屏障指令依赖项：Oracle/交叉编译/汇编与边界已过，二进制执行受限于 `x86_64` 主机（4 项）

`AdrenoHfi.c` 与 `ArmSmmu4KMmio.c` 在源码层面含 `#if !defined(__aarch64__)` 保护与 `dmb`/`dsb` 内联汇编，当前 `x86_64` WSL 主机无 `qemu-aarch64` 用户态仿真器，因此**未伪造屏蔽或跳过原码的 x86 运行**，已完成下列真实校验并将执行缺口显式留待 ARM64 主机：

| 审计项 | 状态 | 已完成验证 | 未执行原因 |
| --- | --- | --- | --- |
| `check-adreno-hfi` | **ORACLE + AARCH64/iOS16 COMPILED（未在主机运行）** | pinned `a6xx_hfi.{c,h}` 抽取 oracle + `aarch64-linux-gnu-gcc` 生成 `test-hfi.aarch64` + iOS16 汇编实见 `dmb oshld`/`dmb osh`/`dsb oshst` + C++ 边界 `_AdrenoHfiInitializeStopped`/`_AdrenoHfiExchange` | `x86_64` 主机无 `qemu-aarch64` |
| `check-adreno-hfi-startup` | **ORACLE + AARCH64/iOS16 COMPILED（未在主机运行）** | pinned `a6xx_{hfi,gmu}` 抽取 oracle + `test-startup.aarch64` + iOS16 零 SIMD + C++ 边界 `_AdrenoHfiStartupRun` | `x86_64` 主机无 `qemu-aarch64` |
| `check-adreno-hfi-votes` | **ORACLE + AARCH64/iOS16 COMPILED（未在主机运行）** | pinned `a6xx_{gmu,hfi}` + `tcs.h` 抽取 oracle + `test-votes.aarch64` + iOS16 零 SIMD | `x86_64` 主机无 `qemu-aarch64` |
| `check-smmu4k-program` | **ORACLE + AARCH64/iOS16 COMPILED（未在主机运行）** | pinned `arm-smmu.{c,h}` 寄存器与 `TCR2->TCR->TTBR0->SCTLR` 写入顺序断言 + `test-program.aarch64` + iOS16 `ArmSmmu4KMmio` `dsb sy`/`ldr`/`str` + 零 SIMD + C++ 边界 | `x86_64` 主机无 `qemu-aarch64` |

### 4.3 本轮离线不适用项（7 项）

- **Mesa / AirNir 编译器依赖（4 项 N/A）**：`check-adreno-constant-commands`、`check-adreno-constant-uploads`、`check-adreno-raster`、`check-adreno-shader-bindings`（工作区无 `build/mesa-ir3`、`build/air-nir` 与 `.cache/mesa-work`）。
- **QEMU HVF 实机/虚拟机断点检查（3 项 N/A）**：`check-adreno-firmware-checkpoints`、`check-adreno-pm4-checkpoints`、`check-smmu4k-checkpoints`（需 macOS QEMU HVF 运行产生的 `gdb-stop.json`）。

## 5. 后续进入 Phase 3（内核集成与上机前）需补齐的明确缺口

1. **重建 `headers-0.bin` / `xnu-objects-0.bin`**：待上层集成批准后，把 `patches/gpu/xnu/` 接入 `profiles/nuwa/{headers.py,xnu-objects.py}`，以替代本次临时头文件叠加层，并在真实 XNU 构建内完成 `osfmk/kern/task.c`（含 MIG 头文件）的完整编译与符号链接。
2. **补齐板级投票与显示链路闭合符号**：实现 `NuwaGmuVotes.c`（解决 `_ShengGmuBuildStartup` 未定义；需按设备实测 `0x81c60000` `aop-cmd-db` 填充 `NuwaGmuVotesSource.h` 中标记 UNKNOWN 的字段），并在链接阶段接入 `GopFramebuffer`（解决 `_native_gop_handoff_call`/`_native_gop_handoff_memory`），同时补充 `NativeAdrenoPublish.cpp` / `Service.cpp` / `{Gmu,Smmu}Service.cpp` 的 `late_transform` 或 `XnuPrelink` 调度整合。
3. **在 ARM64 主机或含 `qemu-aarch64` 环境复跑 4 项 AArch64 屏障单测**：运行已编译出的 `test-{hfi,startup,votes,program}.aarch64`（或直接在 macOS ARM64 主机用 ASan/UBSan 运行 `check-adreno-{hfi,hfi-startup,hfi-votes}.py` 与 `check-smmu4k-program.py`）。

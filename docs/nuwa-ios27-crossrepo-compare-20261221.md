# nuwa iOS 27.0.1 24A446 跨仓对比（fuxi / sheng / pubglite55，2026-12-21）

## 结论

1. **最可能的 slot 50→27 停因是 DEVELOPMENT 内核的调度卫生检查默认 PANIC**：nuwa 内核编译带 `SCHED_HYGIENE_DEBUG` 且 `XNU_PLATFORM_iPhoneOS`，默认 `interrupt_masked_debug_mode=2 (PANIC, 500 µs)`、`sched_preemption_disable_debug_mode=2 (PANIC, 1 ms)`；nuwa 的 `BOOT_ARGS` 和 ADT `/chosen` 都没有关闭它们。fuxi 与 sheng 都显式关闭：sheng 在 `package/BootWatchdogPolicy.c` 的 `PE_builtin_boot_args` 里写 `sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 validation_disables=0x11040`；fuxi 在 `board.toml` 写这两个 `=0` 并额外加 `fuxi-interrupt-masked-off.patch` 把默认值改为 OFF（其 HANDOFF 记录多次卡死就是“关中断超过 500 µs 即 panic”，且 `board.toml` 的 `interrupt-masked-debug-mode=0` 未进实际启动参数）。nuwa `panic_screen=false`，所以该 panic 在屏幕上表现为色块停在原处。
2. **slot 51 的颜色不能证明 `PE_lockdown_iokit()` 已返回**：`source_corecrypto14_bootstrap()`（prng）在 lockdown 之前就向 slot 50 写橙、slot 51 写青；lto3 中 slot 50 变白证明 `machine_lockdown()` 返回，但 slot 51 青色可能仍来自 prng。因此真实停点窗口是 `PE_lockdown_iokit()`（`StartIOKitMatching`）或 `vm_set_restrictions()` 或 `kperf_init_early()`，其中 `kperf_init_early()` 的 `ml_wait_max_cpus()` 是唯一显式无限等待点（等 `ml_set_max_cpus()`，仅 `ArmCpu::start` 经 `IOCPUInterruptController::initCPUInterruptController()` 调用）。
3. **4 个 Image4/TXM stub 不是当前卡点**：fuxi 保留同样 4 个 `com.apple.security.Image4` stub（偏移/长度一致）仍能进系统；fuxi 另有 4 个 stub + 1 个 missing。
4. **fuxi/sheng 的 CPU 拓扑、GIC 与 nuwa 同构**：ADT `/cpus` 8 核 reg 0x000–0x700、cluster-type 3E+5P、`/psci` smc、`/arm-io` ranges 与 `intc` reg（物理 0x17100000/0x17180000、stride 0x40000、compatible `arm,gic-v3`）都能通过 `ArmCpu::mapGic()` 的静态检查；`ArmCpu::start` 二进制里确实依次调用 `mapGic/initDistributor/wakeRedistributor`，随后经 vtable 调 `initCPUInterruptController`（其中唯一 `BL _ml_set_max_cpus` 在 0xfffffff00b377ce0）。没有证据显示 ArmCpu 源码或匹配 personality 缺失。
5. **次一级差异**：nuwa 组件清单没有 fuxi/sheng 都有的 `SoftwareAES`，且 nuwa 的 `[payload.adt]` 缺 `persistent_data = true`，实际 lto3 ADT `/chosen/ephemeral-storage=1`（Data 为内存卷，不满足持久化里程碑）；前者在 arm64e 下 fuxi/sheng 同样没有 `CONFIG_XNU_NATIVE_AES=y`，不影响早期启动；后者要进持久化阶段前补上。
6. **BOOT_ARGS 预算**：当前 546 B；加 `wdt=-1`（8 B）→ 554 B < 608 B，可在不改 `-v`/其他参数的前提下关闭两项卫生检查；直接加两个 `=0` 参数会超过 608 B。`wdt=-1` 在 xnu 中同时置 `zone_exhausted_timeout=-1` 并关闭两项卫生检查（`osfmk/arm/arm_init.c:589`）。

## 六项对比

### 1. Image4/TXM stub

| 项 | nuwa | fuxi |
| --- | --- | --- |
| `com.apple.security.Image4` stubs | `0xfffffff00b11beac/bf24/bf90/bfb0`（30/27/8/6 指令） | 同 4 个（`0xfffffe000b1329e8/a60/acc/aec`，长度一致） |
| 其他 stub | 无 | AppleARMPlatform、ApplePMGR、FairPlayIOKit、AppleImage4 各 1 |
| missing | 无 | AppleARMWatchdogTimer 1 |
| 启动结果 | 停 slot 50→27 | 能进系统（相机/HEIC 已验证） |

pubglite55 `scripts/fileset-22G100-d64ap-symbols.json`（98 functions / 14 data / 1 site）只有 TXM→native 绑定先例，例如 `0xfffffff0083f08bc`（16 B）→ `_kernel_image4_get_monitor_exports`（`txm.c` unsupported trap），以及 selector 0x1a/0x1b/0x1c 包装；不覆盖 nuwa 这 4 个复杂包装函数，且无 `TrustedExecutionMonitor/API.h` selector 证据，不能直接照搬。

### 2. kperf / ml_wait_max_cpus / IOCPU / ArmCpu / IOKit matching

- `_kernel_bootstrap_thread` 反汇编（kernel.macho，sha `6958e377…`）顺序：`_PE_lockdown_iokit` → `_nuwa_probe_slot(51)` → `_vm_set_restrictions` → `_kperf_init_early` → `_boot_log_checkpoint` → `_nuwa_probe_slot(27)` → `_bsd_init`。
- `kperf_init_early()`（`osfmk/kperf/kperf.c:77`）先 `ml_wait_max_cpus()`；`ml_wait_max_cpus()`（`osfmk/arm/machine_routines_common.c:1383`）在 `max_cpus_initialized != MAX_CPUS_SET` 时 `lck_mtx_sleep` 无限等待。
- `ml_set_max_cpus()` 在本内核的调用点只有 `IOCPUInterruptController::initCPUInterruptController(int,int)`（`iokit/Kernel/IOCPU.cpp:632`，BL 0xfffffff00b377ce0）；`AppleARMSMP` 的调用因 BCM2837 未定义 `USE_APPLEARMSMP` 不参与。`ArmCpu::start` 引导核路径先 `prepareGic()`（`mapGic/initDistributor/wakeRedistributor`）再 `IOCPU::start`，最后 `new IOCPUInterruptController` + vtable 调 `initCPUInterruptController(cpuCount,1)`；若 `prepareGic()`/`IOCPU::start` 失败，或 `ArmDTPlatform::configure()` 失败导致 CPU nub 未发布，`ml_set_max_cpus` 永远不被调用，kperf 就会永远睡眠。
- nuwa 实际 lto3 ADT（从 payload.img 取出的 `kernel.macho.adt`，sha `6d0027e7…`）含：`/cpus` 8 个 cpu0–cpu7（reg 0x0/0x100/…/0x700，state 首个 running，cluster-type E×3+P×5，timebase 0x124f800）、`/psci` smc、`/arm-io` ranges=(0,0x17000000,0x1000000)、`/arm-io/intc` reg=[0x100000,0x10000,0x180000,0x200000]、compatible `arm,gic-v3`、redistributor-stride 0x40000、`/defaults` vmm-present=1/sleep-disabled=1/kern.maxvnodes=78848、`/options` 空、`/chosen` 含 NVRAM proxy 与全部身份属性。`mapGic()` 的所有长度/范围/stride 检查均满足；fuxi 生成的 ADT 结构等价（物理地址同为 0x17100000/0x17180000）。
- 关键差异（调度卫生检查）：
  - 编译命令含 `-D SCHED_HYGIENE_DEBUG` 与 `-D XNU_PLATFORM_iPhoneOS`（`tree/build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/compile_commands.json`）。
  - `osfmk/arm/arm_init.c:131` 默认 `interrupt_masked_debug_mode = SCHED_HYGIENE_MODE_PANIC`，iPhoneOS 超时 `12000` ticks = 500 µs；`osfmk/arm/preemption_disable.c:240-256` 默认 `sched_preemption_disable_debug_mode = SCHED_HYGIENE_MODE_PANIC`，阈值 `24000` ticks = 1 ms。
  - nuwa payload kernel_args（546 B）不含 `interrupt-masked-debug-mode`、`sched_preemption_disable_debug_mode`、`wdt=-1`；ADT `/chosen` 也没有 `machine-timeouts`。
  - sheng：`package/BootWatchdogPolicy.c:81` 的 `PE_builtin_boot_args` 含 `sched_preemption_disable_debug_mode=0 interrupt-masked-debug-mode=0 validation_disables=0x11040`；注释说明默认 mode 2 会 panic（实测 workqueue 线程 priority change 关中断 786 µs 触发）。
  - fuxi：`board.toml` kernel_args 有这两个 `=0`（其参数行 997 B，超过 608 B 后段被截断，故又加 `patches/xnu/fuxi-interrupt-masked-off.patch` 把默认改为 OFF；HANDOFF 明确记录多次卡死是该 500 µs panic）。
- 该 panic 发生位置可在 `PE_lockdown_iokit`/IOKit matching（`ArmDTPlatform::configure`、`IOCPU/ArmCpu::start` 含 GIC MMIO 轮询）或 `ml_wait_max_cpus` 等待期间；因 `panic_screen=false`，屏幕只会停在最后画出的色块。缺新探针无法在两种停因间二选一，但这是跨仓对比中唯一与 slot 50→27 窗口直接相关且被两个可启动板显式关闭的开关。

### 3. 补丁集差异

- nuwa `patches/xnu-12377/series` 基本是 sheng 子集 + nuwa 本地 4 个补丁（`aston-iouserserver-compact-dispatch`、`nuwa-jetsam-min-memlimit`、`nuwa-llvm-ptrauth-auth-null`、`nuwa-arm64e-cas-atomics`）；缺 sheng 的 `sheng-psci-idle.patch`、`sheng-edge-prime-cpu.patch`、`sheng-cpu-sched-ccidx.patch`、`sheng-tmp-dyld-initial-page-workaround.patch`。
- 逐补丁 grep `PE_lockdown_iokit|StartIOKitMatching|ml_wait_max_cpus|ml_set_max_cpus|kperf_init_early|vm_set_restrictions|initCPUInterruptController|max_cpus_initialized`：三仓 patch 目录均无命中；sheng-bootstrap-checkpoints / headless 只加 `startup_checkpoint` 弱调用，无行为改动；`zzzz-sheng-ipados27-bringup` 的 bsd_init 改动在 bsd_init 内部，不在 slot 50→27。
- fuxi 独有的早期补丁（`fuxi-ios27-bringup.patch`、`fuxi-8gib-bootstrap-tables.patch`、`fuxi-interrupt-masked-off.patch` 等）中只有 `fuxi-interrupt-masked-off.patch` 与 slot 50→27 直接相关（见第 2 项）；fuxi 的 `fuxi-ios27-bringup.patch` 未改 startup.c/pe_init.c/kperf/ArmCpu。
- 基座差异：nuwa 用 `UniXNU-upstream`（`nuwa-ios27-base`），fuxi/sheng 用 `../UniXNU`。nuwa 的 arm64e XNU 补丁系列比 `UniXNU` 多约 25 个补丁（如 `arm64e-workloop-active-eventsource`、`native-modload-lock-order`、`iokit-platform-serial-string`、`arm64-aff2-mpidr-and-16cpus`、`arm64-ccidx-cache-info` 等）；未发现它们改 kperf/ArmCpu/PE_lockdown 路径，但 `arm64-aff2-mpidr-and-16cpus` 把 `MAX_CPUS` 改为 16（对 8 核拓扑无影响）。

### 4. defconfig / board 配置差异

- nuwa defconfig 未显式写 `CONFIG_XNU_SOURCE_CORECRYPTO14`、`CONFIG_XNU_SOURCE_PTHREAD`、`CONFIG_XNU_ARM_DT_PLATFORM`、`CONFIG_XNU_ARMCPU`、`CONFIG_XNU_NATIVE_ARCH_TIMER`、`CONFIG_XNU_NATIVE_PAN`，但由 `arch:configs/common.config`（arm64e）提供，合并后的 `.config` 实际包含它们；fuxi 在 defconfig 显式重复写，仅冗余。
- nuwa `config_fragments` 缺 `soc:configs/sm8550.config`（只有 `CONFIG_XNU_NATIVE_ADRENO=y`），nuwa 已在 defconfig 写同一项，无差异。
- 三仓均无 `CONFIG_XNU_NATIVE_AES=y`（arm64e common.config 不含该项）；fuxi/sheng 的 `SoftwareAES` 组件在 iOS/iPadOS 上不会生成 `NativeAES` personality（`native-aes-personality.patch` 受 `#if XNU_NATIVE_AES` 保护）。sheng 文档说明 macOS 26C5035r 上由 board probe 启动 NativeAES，AppleImage4 才能找到它；nuwa 没有该组件，但当前不是 slot 50→27 的差异项（fuxi 同样无 NATIVE_AES）。
- 启动参数差异：nuwa 546 B；fuxi 997 B（>608 B 截断，故用补丁兜底）；sheng 靠 `PE_builtin_boot_args` 承载固定开关。nuwa 未关闭卫生检查（见第 2 项），也未包含 `armcpu-edge=1`/`edge-prime-cpu=7`（调度性能项，非早期卡点）。
- nuwa `[payload.adt]` 缺 `persistent_data = true`：lto3 ADT `/chosen/ephemeral-storage=1`；fuxi 有 `persistent_data = true`，无此属性。进入持久根卷里程碑前需补。

### 5. DTS/ADT CPU 拓扑

- 三仓共用 `UniXNU-sm8550-common` 的 `dts/sm8550.dtsi`（nuwa feeds 固定 `507be685…`，与 fuxi/sheng 相同；本地检出另见 `a9f45dc6` 说明）。nuwa.dts 给 cpu0–2 标 E、cpu3–7 标 P，生成 ADT 与 fuxi 一致（8 核、timebase 0x124f800、psci smc、gic-v3）。
- `board.toml` 的 `payload.adt.cpu_regs`、`psci_method` 只对 schema 1 旧生成器有效；schema 2 实际由 `dts/nuwa.dts` + `sm8550.dtsi` 经 `scripts/unixnu/devicetree.py` 生成，结果与实机 FDT 一致。
- nuwa ADT `/arm-io` 只有 `intc`（ufshc/ufsphy/gpu/iommu 在 nuwa.dts 中 status=disabled），fuxi ADT `/arm-io` 含 intc/ufshc/ufsphy；这不影响 `mapGic()`（它只读 `/arm-io` 的 ranges 和 `/arm-io/intc` 的 reg/compatible/stride）。
- nuwa ADT `/product` 继承 D94AP profile（iPhone 16 Pro Max 等），fuxi 用 V57AP；`/defaults` 除 maxvnodes（78848 vs 66560）外相同；`/options` 均为空节点；`/chosen` 均有 NVRAM proxy、身份属性、`amfi-only-platform-code=1`、`kernel-ctrr-to-be-enabled=0`。

### 6. pubglite55 TXM fixture

- `scripts/fileset-22G100-d64ap-symbols.json` 的结构为 `{inputs, functions(98), data(14), sites(1)}`；TXM 相关先例为 `_code_signing_configuration`（240 B→native）、`_query_trust_cache`、`_query_trust_cache_for_rem`、`_check_trust_cache_runtime_for_uuid`、`_developer_mode_state`、`_restricted_execution_mode_*`、`_set/get_local_signing_public_key`、`_unrestrict_local_signing_cdhash`、`_kernel_image4_get_monitor_exports`（16 B，调用 `txm.c` unsupported trap）。
- 这些先例都是单入口/小包装；nuwa 剩余 4 个 stub 是 30/27/8/6 指令的复合函数（Image4/TXM 交互），pubglite55 fixture 中没有对应 native 符号或等价 selector 证据。fuxi 保留同 4 个 stub 仍可启动，说明它们不影响 slot 50→27。

## 建议下一步（未执行）

1. 在 nuwa `board.toml` kernel_args 加 `wdt=-1`（546→554 B，仍 <608 B），或改 kernel 默认把两项 hygiene mode 置 OFF（如 fuxi 补丁）；重编 payload 后上机验证 slot 27/28/29 是否出现。若仍停在 50/51，再加 `PE_lockdown_iokit` 内部细分探针（需重新授权）区分 `StartIOKitMatching`/`ArmCpu::start`/`ml_wait_max_cpus`。（2026-12-21 已按 `wdt=-1` 执行 lto4，slot 27–29 仍未出现，见 `docs/nuwa-ios27-lto4-observation-20261221.md`。）
2. 持久化阶段前在 `[payload.adt]` 加 `persistent_data = true`，消除 `/chosen/ephemeral-storage=1`。
3. 如后续需要 AppleImage4 完整启动，可评估引入 `SoftwareAES` 并在 arm64e 下启用 `CONFIG_XNU_NATIVE_AES=y` + prelinked crypto bootstrap（当前 nuwa 用 `source`，直接开会触发 `NativeAES currently requires the qualified original AES/crypto prelink closure`）。

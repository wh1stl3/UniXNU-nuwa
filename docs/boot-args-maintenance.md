# `nuwa` Boot Arguments 维护指南 (`#61`)

> 适用于 `UniXNU-nuwa`（`main` 分支，iOS 18.6.2 `22G100`，SM8550，原生 `16 KiB` 页）。

## 为什么要瘦身 `BOOT_ARGS`

DarwinBoot/XNU 对命令行 `CommandLine` 存在硬上限 **`608 B`**（由 `profiles/nuwa-ios18/unixnu-payload.py` 校验）。`#61` 之前，`profiles/nuwa-ios18/boot_args.json` 包含 34 项（**`593 B / 608 B`**，仅剩 `15 B` 余量）。

在 `nuwa` 实机验证中已证实：XNU `pexpert/gen/bootargs.c`（经 `zzzz-sheng-ipados27-bringup.patch` 扩展）里：
- **`PE_parse_boot_argn()` / `PE_parse_boot_arg_str()`** 只查询 **命令行 (`PE_boot_args()`)** 与 **`PE_builtin_boot_args[]`**，**不会**查询 ADT `/defaults`。
- **ADT `/defaults`**（`board.toml` `[adt.defaults.u32]`）只服务于 **`PE_get_default()` / `IODTGetDefault()`**。

因此，将纯 `PE_parse_boot_argn()` 开关从 `boot_args.json` 迁入 **`package/BootWatchdogPolicy.c` 的 `PE_builtin_boot_args[]`** 后，命令行从 **`593 B` 降至 `92 B`**（释放 `501 B`，远低于 `<= 220 B` 软预算），且**零改只读上游驱动**。

## 解析优先级

1. **Tier 1 — 命令行**（`profiles/nuwa-ios18/boot_args.json` / `board.toml` `[payload].kernel_args` → `unixnu.toml` `args`）：最高优先级，可随时覆盖下面两层；同时是用户态 `sysctlbyname("kern.bootargs")` 唯一可见的层。
2. **Tier 2 — 内核内建默认**（`package/BootWatchdogPolicy.c` `PE_builtin_boot_args[]`）：仅 `PE_parse_boot_argn()` / `PE_parse_boot_arg_str()` 在命令行未给出时回退读取，无 `608 B` 命令行长度限制。
3. **Tier 3 — ADT `/defaults`**（`board.toml` `[adt.defaults.u32]`，写入 `kernel.macho.adt`）：仅 `PE_get_default()` / `IODTGetDefault()` 读取。
4. **Tier 4 — 驱动/内核代码默认值**（推荐新建 `package/` 开关优先采用 `opt-out` 默认开启）。

因此，**任何 `PE_builtin_boot_args[]` 参数仍可通过在 `boot_args.json` / `unixnu.toml` 临时追加 `key=value` 按启动覆盖（例如 A/B 实验）**。

## Tier 1：必须保留在命令行的参数（`92 B / 608 B`）

| 参数 | 值 | 消费方 | 必须保留原因 |
| --- | --- | --- | --- |
| `wdt` | `-1` | XNU 早启看门狗 | 早启守卫 / 负整数开关 |
| `-no_slto_panic` | flag | XNU 自旋锁超时 | 裸布尔标志 |
| `native-ufs-root` | `1` | XNU / `unixnu/payload.py` | 打包脚本 `check_native_root()` 守卫与根挂载 |
| `pmgr` | `2` | XNU / `unixnu/payload.py` | 打包脚本 `check_native_root()` 与早启 `sheng_pmgr_run()` |
| `vsync` | `121` | `NativeAdrenoMetalV2.mm`（用户态）+ `LegacyDisplayProbe.cpp` | 用户态 Metal 插件直读 `sysctlbyname("kern.bootargs")` |
| `ca-triple-buffer` | `1` | `NativeAdrenoMetalV2.mm`（用户态） | 通过 `kern.bootargs` 开启 `CA_FORCE_TRIPLE_BUFFERED_LATENCY` |
| `ca-free-wakeup` | `1` | `NativeAdrenoMetalV2.mm`（用户态） | 通过 `kern.bootargs` 开启 `nextWakeupTime` 早唤醒 hook |

## Tier 2：`package/BootWatchdogPolicy.c` `PE_builtin_boot_args[]`（`#61` 迁入项）

以下参数仅在内核态通过 `PE_parse_boot_argn()` 读取；均已在 `PE_builtin_boot_args[]` 去重并可由命令行覆盖：

| 分组 | 键与默认值 | 消费方 |
| --- | --- | --- |
| 内核/CPU | `kt_fixed_zones=120`, `use_contiguous_hint=0`, `smp=1`, `armcpu-spi-ipi=1`, `armcpu-self-ipi=1`, `armcpu-idle-latency-us=12` | XNU / `ArmCpu.cpp` |
| 存储/安全/策略 | `native-source-storage=1`, `data-persist=2`, `disable-watchdogd=1`, `aks=1` | `SourceStorage.cpp`, `BootWatchdogPolicy.c`, `KeyStoreProbe.cpp` |
| 离线显示/DPU | `offline-mobile-graphics-load=1`, `offline-legacy-register=1`, `offline-legacy-gop=1`, `offline-legacy-phase=4`, `offline-legacy-pm=1`, `offline-legacy-validate=1`, `offline-legacy-transfer=1`, `offline-legacy-cpu-present=1`, `vsync-fixed=1`, `fb-logical-w=1284`, `fb-logical-h=2856`, `dpu-scanout=2`, `gop-fence-missed-global=1` | `offline-component-load-probes.patch`, `GopFramebuffer/NativeLegacyDisplay.cpp`, `LegacyDisplayProbe.cpp`, `NuwaFtm5Touch.cpp`, `NuwaDpu9Backend.cpp` |
| GPU/外设 | `gpu-owned-coherent=1`（已有）, `sensors=2`（已有）, `camera=1`, `baseband=1`, `bb-glink=1` | `GpuPowerProbe.cpp`, `Adreno740`, `NuwaCameraProbe.cpp`, `NuwaBasebandProbe.cpp` |

## Tier 3：`board.toml` `[adt.defaults.u32]`（仅 `PE_get_default()`）

| 键 | 值 | 消费方 / 作用 |
| --- | --- | --- |
| `vmm-present` | `1` | XNU / AMFI 虚拟平台分支 |
| `sleep-disabled` | `1` | XNU / IOPM 关闭默认 CPU 空闲睡眠 |
| `kern.maxvnodes` | `78848` | XNU VFS 抬高 vnode 上限 |

## 新增参数准入规则

1. **稳定本方驱动优先代码默认 (`opt-out`)**，不新增 boot-arg。
2. **仅内核态 `PE_parse_boot_argn()` 使用的默认整数开关**：统一放 `package/BootWatchdogPolicy.c` `PE_builtin_boot_args[]`（保持不重复）。
3. **仅 `PE_get_default()` 使用的平台属性**：放 `board.toml` `[adt.defaults.u32]`。
4. **仅满足以下之一时才写入 `boot_args.json`**（并遵守 `<= 220 B` 软预算）：
   - 用户态直读 `sysctlbyname("kern.bootargs")`；
   - 早启裸布尔标志（`-flag`）或 `unixnu/payload.py` 构建期校验项；
   - 临时单次 A/B 覆盖（实验结束后立即撤回）。
5. 保持 `profiles/nuwa-ios18/boot_args.json` 与 `board.toml` `[payload].kernel_args` **严格同步**。
6. 严禁将 PII、凭证或设备唯一标识写入任何启动参数文件。

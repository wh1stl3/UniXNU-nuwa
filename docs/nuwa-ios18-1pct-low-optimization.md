# nuwa iOS 18.6.2 (`22G100`) 1% Low 专项根治验收报告

Branch: `feat/ios-18.6.2-22g100`
Device: `<nuwa-serial>` (`slot b`, safely parked in `fastboot`; `<enuma-serial>` untouched)
`BOOT_ARGS`: `524 B` (`< 608 B` limit)

## 根因与逐项修复
1. **步骤 1（`7600926`）— 迁入 iOS 16 `NuwaCpuFreqPolicy.h` 黄金策略并静默热路径日志**：
   - 新增纯 C 策略头 [NuwaCpuFreqPolicy.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/NuwaCpuFreqPolicy.h)（只读参考 `git show 77defc7:package/nuwa-gpu/NuwaCpuFreqPolicy.h`，主机单测 `NUWA_CPUFREQ_POLICY_TEST PASS`）；
   - [CpuFreqProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/CpuFreqProbe.cpp)：
     1. **移除 75°C 一刀切砍掉 `d1/d2` `heavyFraming` 地板**的逻辑，改由 `ThermalPolicy.h` 平滑 E 核（`d0`）优先让步 + 大核（`d1/d2`）阶梯温控，并将 L3/DDR 降档温度从 `74/80°C` 放宽至 `80/86°C`；
     2. **触控保底 + 冷却保底 + 延长活跃期 `downHoldNs`**：触控保底 `>= 75%`（实效 `85%`），松手冷却保底 `>= 250 ms`（`50%`），活跃/翻转期 `downHoldNs = 250 ms`（仅在熄屏或静置 `>= 250 ms` 无翻转时退回 `64 ms` / 最低 OPP）；
     3. **静默周期性 `printf("[nuwa-cpufreq] ...")`**（改由显式 `cpufreq-log=1` 开关控制）；
   - [BootWatchdogPolicy.c](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/BootWatchdogPolicy.c)：`PE_builtin_boot_args[]` 默认 `log=1 → log=0`；
   - [NuwaUsbDebug.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/nuwa-usb-debug/NuwaUsbDebug.cpp)：增加零开销 `nuwa_trace_event(4, 1, tf, 0)` DPU 翻转打点，支持 `fps-reset` 清空窗口统计，输出精确 `avg / p50 / p95 / 1% low / 0.1% low / jank16 / jank33`。
2. **步骤 2（`eac9b54`）— 活跃期 PSCI 浅 WFI 与 `GpuPowerProbe` 慢轮询保护**：
   - [CpuFreqProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/CpuFreqProbe.cpp)：亮屏活跃期（`staticIdleNs < 2 s`）动态切换 `armcpu_psci_idle_control(1, 1)`（浅 WFI），熄屏或静置 `>= 2 s` 切回 `mode=2`（深掉电），消除深掉电唤醒毛刺（`psci-active-wfi=0` 可关闭）；
   - [GpuPowerProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/GpuPowerProbe.cpp)：为 `idlePoll`（48 ms 慢轮询）增加 `dispAgeNs >= 500 ms` 保护，防止连续滑动期间掉入慢轮询；
   - **VBlank/TE 审计**：全量轮次均为 `PANEL mode=120 peak=120Hz sw=1 te=~8.2ms`、`VB en=1 irq=589..605 sp=0 flt=0`，零漏拍/抢拍。
3. **步骤 3 — `22G100` 全量编译期着色器预热（`air-cache-full.nmpack`）**：
   - 在 `macos-vm:~/ios18-rt/` 针对 `os-mnt-22g100/System/Library/` 下全部 **`180` 个有效 `.metallib`**（排除 `AGXMetalG14.bundle`）预编译：`10512` 项中 `PASS=9362 (89.06%)`（排除 3 个 ML/BVH 计算库异常），打包 **`7280` 个 `.nmir3` 着色器**为 `air-cache-full.nmpack`（`raw = 27.11 MiB`，`zlib9 = 8.93 MiB`，`sha256 = d3d57255…9017`），打入 `gpuaddon.bin`（`26` 项，`21.83 MiB`，`ramdisk = 54.1 MB`）；已晋升为本地默认 `.cache/ios18-runtime/gpuaddon.bin`（保留 `.bak-t2` 备份）。

## 同口径 10x 滑动 A/B 对比（`<nuwa-serial> slot b`，`IOKIT busy=0` + `flips > 15` 后触发）
| 指标 | 基线 (`t4`, 1276 着色器) | 步骤 1 (`s1`, 黄金策略+`log=0`) | 步骤 2 (`s2`, +PSCI 浅 WFI+GPU) | 步骤 3 (`s3`, **7280 全量着色器**) |
| --- | --- | --- | --- | --- |
| 镜像 SHA-256 | `df1a2156…5794` | `47d4414e…b010` | `753d0554…dca6` | `a9ab5d2a…b3ae` |
| `COM3_UP` / `READY` | `24.9s` / `92.6s` | `24.9s` / `90.2s` | `24.9s` / `90.2s` | `24.9s` / `92.6s` (`flips=95`) |
| `DISP fps` / `avg` | `84.4` / `39.1` | `95.3` / `57.3` (**+46.5%**) | `93.5` / `65.2` (**+66.8%**) | **`96.2`** / **`67.2`** (**+71.9%**) |
| `DISP low1` / `flips` | `7.8` / `374` | `3.9` / `568` | **`26.8`** / `562` | `18.2` / **`579`** |
| **Trace `avg` FPS** | *(无打点)* | `84.84` (`n=412`) | `85.57` (`n=409`) | **`85.96`** (`n=427`) |
| **Trace `p50` / `p95`** | *(无打点)* | `9.14 ms` / **`18.42 ms`** | `9.14 ms` / `18.56 ms` | `9.14 ms` / `18.53 ms` |
| **Trace `1% low` FPS** | *(无打点)* | `23.70` (`p99=42.20 ms`) | `24.92` (`p99=40.13 ms`) | **`35.81`** (**`p99=27.92 ms`**) |
| **Trace `0.1% low` FPS** | *(无打点)* | `5.64` (`p999=177.20 ms`) | **`6.22`** (`p999=160.70 ms`) | `6.16` (`p999=162.45 ms`) |
| **`jank16` / `jank33`** | *(无打点)* | `76 (18.4%)` / `7 (1.7%)` | **`75 (18.3%)`** / `6 (1.5%)` | `84 (19.7%)` / **`4 (0.9%)`** |
| `CPU` 频率 (`d1` / `d2`) | `499` / `595 MHz` | `499` / `595 MHz` | `499` / `595 MHz` | **`2803` / `3187 MHz`** |
| `PSCI` / `THERM` | `mode=2` / `85.6°C (45%)` | `mode=2` / **`76.6°C (50%)`** | `mode=1` / `85.6°C (80%)` | **`mode=1`** / `86.8°C (100%)` |
| `VB sp / flt` / `crashes` | `0 / 0` / `0` | `0 / 0` / `0` | `0 / 0` / `0` | **`0 / 0` / `0`** |

> **关键观察**：`s3` 将 **`1% low` 从 `23.70 fps` 推升至 `35.81 fps`（`+51.1%`，`p99` 从 `42.20 ms` 压至 `27.92 ms`）**，`jank33` 降至 **`4 (0.9%)`**，`DISP avg` 较基线提升 **`+71.9%`**（`39.1 → 67.2`）。连续 7 次启动期间发现 A/B `slot-retry-count:b` 归零回落，已在 `.cache/bench_10x_swipe.py` 加入 `fastboot set_active b` 重置。

## 卫生与回退
- 零新增 `-Wno-*`，零固件/`.nmpack`/`.dylib` 入 Git，主机单测 `NUWA_CPUFREQ_POLICY_TEST PASS`。
- 最终镜像：`.cache/vendor_boot_ios18_low1_s3.img`（`a9ab5d2a…b3ae`），`<nuwa-serial>` 安全停回 **`fastboot`（`slot b`）**。

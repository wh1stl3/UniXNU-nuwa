# `nuwa` 16 KiB `#61` `BOOT_ARGS` 瘦身 + `#62` 提频/热控 7 项修复 + `#60 M6` 实机观测（2026-12-31）

> 基线分支：`UniXNU-nuwa` `main`（基于 `1f9e298`），iOS 18.6.2 `22G100` arm64e 原生 `16 KiB`，逻辑分辨率锁定 `1284×2856`，默认 `dpu-ubwc=1`。

## 交付镜像与关键指标

- **产物**：`out/current/vendor_boot-0.bin`
- **大小**：精确 **`100,663,296 B`**（`UNXNFAT1`）
- **SHA-256**：`3de7e92127477de28d51ef4bff264009ee4a3b51ca318c45213d4c2a50c8d3d2`
- **命令行 `BOOT_ARGS`**：**`92 B / 608 B`**（由 **`593 B`** 瘦身 **`-501 B`**，远低于 `<= 220 B` 目标）
- **刷机目标**：仅 `nuwa` `slot b`（`scripts/flash_nuwa_slotb.ps1`），未触碰 `slot a` / `COM4` / `enuma`。

## 阶段一：`#61` `BOOT_ARGS` 瘦身与实证修正

1. 首次实机验证发现：XNU `11417.140.69` 的 `pexpert/gen/bootargs.c`（经 `zzzz-sheng-ipados27-bringup.patch`）中，`PE_parse_boot_argn()` 只查 **命令行 (`PE_boot_args()`)** 与 **`PE_builtin_boot_args[]`**，**不会**查询 ADT `/defaults`（仅 `PE_get_default()` 查 `/defaults`）。虽然 `vendor_boot-1.bin` 中已生成全部 ADT 键，但 `ArmCpu`/`SourceStorage`/`Camera`/`Baseband` 等均未生效。
2. 修正方案：
   - 恢复 `board.toml` `[adt.defaults.u32]` 至纯 `PE_get_default()` 3 项（`vmm-present`、`sleep-disabled`、`kern.maxvnodes`）；
   - 将 26 个纯 `PE_parse_boot_argn()` 开关（去重已有 `sensors=2`、`gpu-owned-coherent=1`）迁入本仓可写的 `package/BootWatchdogPolicy.c` `PE_builtin_boot_args[]`（零改只读上游驱动、命令行仍可覆盖）；
   - `profiles/nuwa-ios18/boot_args.json` 与 `board.toml` `[payload].kernel_args` 仅保留 7 项（`92 B`）：`wdt=-1`、`-no_slto_panic`、`native-ufs-root=1`、`pmgr=2`、`vsync=121`（用户态 `NativeAdrenoMetalV2.mm` 直读 `kern.bootargs`）、`ca-triple-buffer=1`、`ca-free-wakeup=1`；
   - 完整维护指南写入 [boot-args-maintenance.md](boot-args-maintenance.md)。

## 阶段二：`#62` 提频/功耗/热控 7 项修复

全部新逻辑均已抽取为纯 C 策略函数并通过 Host C ASan+UBSan (`-Wall -Wextra -Werror`) 单测（`48/48 PASS`）：

1. **`ACV=8` 误挂 Tier 1 修复**：新增 `nuwa_cpufreq_acv_vote(tier)`，仅 `tier >= 2` 返回 `8u`，Tier 1（`34.4 GB/s`）不再强制开 `ACV=8`。
2. **`NuwaPowerOptPolicy.h` 死代码接线**：`CpuFreqProbe.cpp` 改调 `nuwa_pwr_mem_down_hold_ns()`（替换硬编码 `960 ms`）与 `nuwa_pwr_should_cut_boost()`（静态帧提前截断触控尾频），冷却地板收紧至 `50% / 250 ms`。
3. **Prime `100%` 覆盖 Bug 修复**：`NuwaCpuFreqPolicy.h::nuwa_cpufreq_domain_floor_pct()` 在 `heavy_framing` 下统一返回 `50u`，不再覆盖 `CpuFreqProbe.cpp` 的 `90%/82%` 松弛地板。
4. **IFPC `1.2 s` 硬编码移除**：`GpuPowerProbe.cpp` 移除 `bestDispAgeNs <= 1200000000ull`，改用 `NuwaPowerOptPolicy.h` 的 `250 ms` 常量（实机 `IFPC gx-off` 达 `236.2s / 325.5s = 72.5%`）。
5. **CPU 爬坡 + `d0` 桌面 HID + UFS 冷启提频**：爬坡公式升至 `1.50× / 700 pm`（`nuwa_cpufreq_ramp_need_khz()`）；桌面非重渲染触控将 `d0` 拉至 `75%`（`nuwa_cpufreq_d0_hid_floor_pct()`）；接入基于 `native_data_io_reads` / `native_data_io_read_bytes` 的非雪球 `800 ms` UFS 冷启提频（`nuwa_cpufreq_ufs_cold_boost_step()`）。
6. **GPU DCVS 非触控帧响应**：`sheng_gpu_dcvs_decide()` 增加需求门控 `display_wake`（`touch || sum_busy >= 8% || sum_busy >= 4 ms`）、顶频阶跃由 `85%` 降至 `65%`、比例增益升至 `125%` 并增加 `>= 45% -> L6` 中高载地板；`GpuPowerProbe.cpp` 默认启用 `gpu-dcvs-display-wake=1` 并提供真实 `sheng_gpu_note_display_wait()`（移除 `NuwaStage1Stubs.cpp` 空桩）。
7. **热控对齐 `pubglite55` + `gold_shed` 多核释放**：
   - `ThermalLevel.h`：CPU `80/86/100°C`、GPU `76/82/100°C`，排除充电限流 `THERMAL_LEVEL_EXT_CHG`（`BmThermalLevel`）误触发系统压力等级（保留 `100°C` SoC 与 `47°C` 电池红线）。
   - `ThermalPolicy.h`：GPU 热控阶梯由 `72/76/80°C` 上调至 `80/84/88°C`（`2°C` 迟滞，L3=`4`、L4=`1`）。
   - 新增 `sheng_gold_shed_update_ex(..., d1_sum_busy)`，在 `d1_sum_busy >= 2200` 时立即自动释放被停泊的 Gold 核心。
   - **`game_knee` / `anti_lmh` 评估**：当前桌面 4 轨与轻载场景下尚未出现长时间重 3D 稳态 LMh 争抢，优先保留 `d0` E-shed + `d1` LMh cap + `gold_shed` 多核自动释放，避免引入额外全局锁频影响爆发帧响应；后续在 120 Hz 重游戏专项（`#52`）中按需评估接入。

## 阶段三：`#60 M6` 120 Hz VBlank Latch Pacing + E6 `2 s` EM-Cycle 防抖

1. 在私有构建路径 `profiles/nuwa-ios18/stage_board_display.py` 与 `stage_kernel_link.py`（零改只读 `../UniXNU-upstream/`）接入：
   - `hwVblankTick()` 显式清 `latchCoarseWake=false`（与 `apply_nuwa_dpu_fp16.py` 协同）；
   - `fenceTimer` 超时由 `12 ms` 收紧至 `8 ms`；
   - `gop-fence-missed-global=1`（通过 `PE_builtin_boot_args[]` 默认开启）；
   - `stopVsync()` 完整注销 `sheng_dpu_vblank_register(nullptr, nullptr)` / `vblankWakeSource` 并重置 `periodEst`/`measuredPeriod`/`lastConfirmedLatchAbs`。
2. 新增纯 C 头文件 [NuwaEmCycleDebounce.h](../package/NuwaEmCycleDebounce.h)（`325/336` 迟滞、`332/335` 保持、`2000 ms` 驻留防抖），接入 `AppleARMBacklight.cpp` `panelDsiWorker()` 并对齐 `NuwaPanelProbe.cpp::syncEm16Locked()`；附单测 `tests/test_nuwa_em_cycle_debounce_host.c`（`PASS`）。

## 阶段四：实机全外设验收与同温 4 轨 A/B

### 1. 全外设零回归（开机 `NUWA_PORT=COM5 elapsed=21.3s`，`key home` 解锁后实测）
- `ADDN files=40 wr=0 same=40 fail=0 err=0`
- `IFPC req=1 st=1 gx=0x3 off=11589 on=5929 fw=1812 ret=21723 fail=1 ito=0 reg=61 pr=157/157`
- `CPUW sched init completed=1 | idle latency us=12`
- `DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`SWP2 stage=10 calls=5472 ok=5472 rej=0`
- `DATA st=2 er=0 why=ok`、`WIFI st=17 err=0`、`BT st=2 rc=0`、`AUDIO st=60 rc=0`、`SENS st=5 err=0`
- `ACM st=1 kb=1/2 pw=0`、`BB st=4 step=8 err=0`、`CAM uc=1(cameracaptured,t=0)`
- `IOKIT busy=0 (quiet)`、`LAST_HANG none`、`crashes=0`

### 2. 同温凉态 4 轨 `NUWABIN1 REPEAT` A/B（对比 `a740_vsc_nom1` 基线）

测试起始温度：`HOME 48.3/46.7/47.7°C`、`TODAY 46.3/45.9/46.1°C`、`APP_LIB 47.1/45.9/46.9°C`、`CC 46.7/45.9/46.1°C`（与 `a740_vsc_nom1` 基线 `49.5/49.1/49.7°C` 同温凉态区间）。

| 轨道 | `a740_vsc_nom1` 基线 | 本轮 (`freq62_m6`) | 变化 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X` | `115.59 fps` / `1x=96.4%` / `slow=37` | **`116.68 fps` / `1x=96.6%` / `slow=33`** | `+1.09 fps`，`-4` 慢帧（seg#3/#5/#7/#9 全 `100.0%`） |
| `CC_SWIPE` | `113.61 fps` / `1x=97.6%` / `slow=15` | **`120.88 fps` / `1x=99.9%` / `slow=2`** | **`+7.27 fps`，`-13` 慢帧（`-86.7%`）** |
| `TODAY_VIEW` | `101.42 fps` / `1x=92.0%` / `slow=40` | **`109.24 fps` / `1x=92.7%` / `slow=31`** | **`+7.82 fps`，`-9` 慢帧（`-22.5%`）** |
| `APP_LIBRARY` | `102.27 fps` / `1x=84.6%` / `slow=51` | **`106.75 fps` / `1x=88.3%` / `slow=39`** | **`+4.48 fps`，`-12` 慢帧（`-23.5%`）** |
| **总慢帧** | **`143`** | **`105`** | **`-38` 帧（`-26.6%`）** |

### 3. 静置 `pwr` 遥测与保电处置
- `PWR_GPU`: `tot_ns=325.54s busy_ns=10.74s`（**`3.30%`**，对比基线 `6.18%`），`ifpc_off_ns=236.15s`（**`72.5%`**）；`L1=263.18s (80.8%)`、`L8=60.86s (18.7%)`。
- `PWR_MEM`: `T0=20.15s`、`T1=163.74s (50.3%)`（已无 `ACV=8`）、`T2=141.77s`。
- `PWR_PANEL`: `120Hz=211.54s`、`60Hz=39.86s`、`30Hz=1.99s`。
- 测后温度：`THERM cpu=66.8C gpu=55.0C ddr=56.5C cap=100%/L8`。
- 测后电量与电流：`PWR_BAT pct=100 mv=4461 ma=-253 mw=-1128`；因净放电 `253 mA > 100 mA`，已按电池安全硬红线立即 `fastboot` 重启退回 `fastboot` 保电。

## 备注
- 临时 trace 目录 `.cache/perf_62_61_m6/` 已删除，零二进制/截图/PII 入 Git。
- 因测后净放电触发保电退回 `fastboot`，本轮未追加 `SLEEP` 独立轮次；后续待充电稳定后按需复核。

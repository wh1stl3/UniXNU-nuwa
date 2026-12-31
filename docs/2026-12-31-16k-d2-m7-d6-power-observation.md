# 2026-12-31 `#62` 降耗两件套 + `#60 D6` (EL1 `FEAT_SSBS`) + `#60 D2 进阶 + M7` (`NativeMetal`) 实测观测

- **候选镜像**：`.cache/vendor_boot_ios18_d2m7_d6_pwr1.img`（`100,663,296 B`，`UNXNFAT1 @ 4096`，SHA-256 `d42e1b4082bf679464f402b02e7147712731c54df80244da901268b6ca8d6cf6`），刷入 `nuwa` `slot b`（未触碰 `slot a` / `COM4`）。
- **架构基线**：原生 `16 KiB CPU + 4 KiB SMMU`（`MEM pg=16384/16384/16384`）、`1284×2856`（`screenType=19`）、默认 `dpu-ubwc=1`、`M1=NO`、`boot_args.json` 保持 `92 B`。

## 1. 阶段 0：基线（`15e0eed`）独立 120s `SLEEP` 复测
- 开机解锁与初始状态正常：`BAT 100%/4470mV/ma=+327`、`THERM 63.2/49.9/50.5C`、`SLEEP st=1 phase=1 entries=0 spur=0 rc=0`、`ADDN fail=0`、`IFPC reg=61`、`LAST_HANG none`。
- 连续两次复现 `key power` 熄屏等待 `125 s` 后，再发 `key power` 返回 `OK key=0x2 100ms`，随后 `COM5` 断开并自动重启回到 `COM5`（`LAST_HANG none`）。
  - 第 1 次：间隔 `2 s` 发 `key home` 报 `WriteFile failed`；
  - 第 2 次：等待 `5 s` 再发 `key home` 仍报 `WriteFile failed`（复现）。
- 该问题作为基线既有行为如实留档，未阻断后续阶段推进。

## 2. 阶段 1A：`#62` 通用降耗两件套
- **WI `50 ms` run-gap 滤波**（`package/power/NuwaSchedPolicy.h`）：
  - `NUWA_WI_MAX_FRAME_NS` 从 `35 ms` 调至 `50 ms`（覆盖 20–120 Hz 连续交互帧，仍严格过滤 `100 ms` 的 10 Hz 时钟秒针刷新）；
  - 新增 `nuwa_wi_should_boost_overrun(slot, cont_run, overrun, touch_active)`，仅在 `overrun && (cont_run || touch_active)` 时触发提频，消除静止单帧 `CA_RENDER`/`COMPOSITOR` 误抬频。
- **轻载滑动 / 静止 Prime 动态停车**（`package/power/NuwaPrimeParkPolicy.h`）：
  - 静止 `150 ms` 或轻载滑动 `250 ms`（Gold `< 45%` 且 Prime `< 25%`）通过 `sched_perfcontrol_update_recommended_cores()` 清除 CPU7 bit（`0x7Fu`），与 `gold_shed` 按位与兼容（`0xBF & 0x7F = 0x3F`）；
  - 冷启、计算突发、WI overrun、Prime ≥45%、Gold max ≥65%、Gold sum ≥160%、GPU ≥35% 时零延迟放行；
  - 接入 `package/CpuFreqProbe.cpp`（停 Prime 时同步放开 `d2` 地板，`sheng_cpufreq_snapshot_text` 新增 `prime_park=%u`）与 `package/GpuPowerProbe.cpp`（导出 `weak_import` `nuwa_gpu_busy_pct`）。
- **Host C ASan+UBSan 单测**：新增 `tests/test_nuwa_prime_park_host.c` 并接入 `scripts/run_host_c_tests.sh`（`.github/workflows/ci.yml` 自动执行），全量 **`49/49 PASS`**。

## 3. 阶段 1B：`#60 D6`（EL1 `FEAT_SSBS`）
- 新增 `patches/xnu-11417/nuwa-arm64-ssbs-el1.patch`（不重复合入已有 `arm64-ccidx-cache-info.patch`）：
  - `BCM2837.h` 定义 `HAS_ARM_FEAT_SSBS2 1`；
  - `proc_reg.h` 在 `HAS_ARM_FEAT_SSBS2` 下启用 `SCTLR_DSSBS_DEFAULT = SCTLR_DSSBS`；
  - `start.s` 在 `msr CPACR_EL1, x0; isb sy; #endif` **之后**（保持 `patch-xnu-entry-probe.py` 所需的 `SCTLR/ISB/CPACR` 连续指令序列）检测 `ID_AA64PFR1_EL1[7:4]` 并写入 `S3_3_C4_C2_6` (`1 << PSR64_SSBS_SHIFT_64`, bit 12)；
  - `cswitch.s` 为 `BCM2837` 启用 `gARM_FEAT_SSBS` 门控的 `S3_3_C4_C2_6` 保存/恢复；
  - `pcb.c` 初始化新线程 `savestate->ssbs = 1`。
- 已注册进 `patches/xnu-11417/series` 与 `profiles/nuwa-ios18/profile.json`（`xnu-headers` 节点），`test_nuwa_xnu_headers_split.py` 4/4 `OK`。
- 反汇编验证已真正编入 16K 内核对象：
  - `start.o`: `2450: c9 42 1b d5  msr S3_3_C4_C2_6, x9`（1 处）
  - `cswitch.o`: `mrs/msr S3_3_C4_C2_6`（6 处）
- **构建基础设施根治**：`profiles/nuwa-ios18/stage_xnu_objects.py` 接入 `xnu-restored-headers-cache` 离线优先读取，解决 `ux_patches.prepare()` 重置 `xnu-work` 后 `TrustCache/Types.h` 联网拉取超时卡死 10 分钟的问题。

## 4. 阶段 2：`#60 D2 进阶 + M7`（`NativeMetal` 16K）
在 `mac-mini`（当前 IP `192.168.1.12`）基于 `native-metal-upstream` 完成审计与构建（保持 `M1=NO`，零引入 `libFosl_dynamic.dylib`）：
- **D2 进阶**：
  - 共享磁盘缓存 LRU 上限 `1024 MiB`：新增 `nm_v2_prune_disk_cache_lru()`（默认 `1024ULL * 1024ULL * 1024ULL`），在 `nm_air_cache_store_ex` 后每 64 次写入节流裁剪（保留 `0777/0666` 与原子 `rename`）。
  - 有界 4 线程 / 4 MiB 栈异步 PSO 编译池：**已就绪**（`NativeAdrenoMetalV2.mm:11597-11680` `NMAsyncPipelinePool`，默认 `4u` 线程、`4u << 20` 栈、`QOS_CLASS_USER_INITIATED`）。
  - 链接后 SPIR-V/NIR 即时裁剪：**已就绪**（`ir3_pipeline.cpp:11189..11492` 立即 `ralloc_free(nir)` 及全部中间克隆）。
- **M7 逐项审计**：
  - `YCbCr 540/543`：**已合入**（`NativeAdrenoMetalV2.mm` `bindBiPlanarYCbCr` 扩展 `rawMtlFmt == 540u || rawMtlFmt == 543u`）。
  - `emitter.cpp` GMEM→SYSMEM 回写：**已就绪**（`emitter.cpp:1987, 2460, 4029-4034, 4125-4457` 已含 barrier 重评估、pre-VSC demotion 与 `store_cp_blit`），跳过重复修改。
  - `air-to-nir` `inttoptr` sampler：**已就绪**（`air_to_nir.cpp:6328` `IntToPtr` 支持 64-bit `global_va` 与 `addr_space == 2u`），跳过重复修改。
  - `vertexAttributes`：`NativeAdrenoMetalV2.mm:23746` 当前返回 `@[]`；因 `MTLVertexAttribute` 构造依赖私有 init 风险较高，本轮保守跳过并记录依据。
- **16K 重签与重组**：
  - `NativeAdrenoMetal`（`16,298,480 B`，SHA-256 `626cceea14213668ef649f871f7de2d1ebf011ba247a0a64daee083e28a57dba`，`CDHash=b614e9928f94c85325120112916b62b3ebd19dd2`）；
  - `OVERLAY_OK entries=40 mach_o_cdhashes=13 air_cache=26234765 addon_bytes=23738216 trust_bytes=83840`；
  - `gpuaddon.bin` SHA-256 `7081c9595239e5ace11708f7b3cc3f2cde731ab37cc1fbc63a459b098dd5ae2b`；
  - `owner-trust.bundle` SHA-256 `491e477dce79e875251659cca8780b1f76313b5f9445072447c26bf94a36211f`。

## 5. 阶段 3：实机验收与降功耗/帧率 A/B 对照

### 5.1 启动与全外设健康检查
- `flash_nuwa_slotb.ps1` 刷入后 `NUWA_PORT=COM5 elapsed=21.5s` 一次开机成功。
- `MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384`、`ADDN files=40 wr=1 same=39 fail=0 err=0`、`IFPC reg=61 fail=0`、`CPUW idle latency us=12`、`DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`DATA st=2 er=0`、`WIFI st=17`、`BT st=2`、`AUDIO st=60 amps=3/0/0`、`SENS st=5 err=0`、`ACM st=1 kb=1/2 pw=0`、`BB st=4 step=8 err=0`、`LAST_HANG none`、`crashes=0`。
- `klog` 检查：`METAL_CACHE_DENY_KLOG_HITS=0`，无 `SIGBUS` / `Fosl` 崩溃。

### 5.2 降功耗与温度对照（显著改善）
| 指标 | 旧基线 `15e0eed` | 本轮 `d2m7_d6_pwr1` | 变化 |
| --- | --- | --- | --- |
| 亮屏桌面静置温度 (`cpu/gpu/ddr`) | `63.2–66.0 / 49.9 / 50.5–51.3 °C` | **`43.2–44.0 / 43.2–43.6 / 43.8–44.2 °C`** | **CPU 骤降 ~20–22 °C** |
| 静置三簇频率 (`d0/d1/d2/L3`) | `787–1555 / 2707–2803 / 595–2227 / 1804 MHz` | **`307 / 1401 / 595 / 307 MHz`** | 全簇下探地板 |
| `PWR_CPUB2`（Prime 最低频/停车档） | — | **`136,390 / 226,965 ms (60.1%)`** | 显著停车降耗 |
| `PWR_MEM` L3 最低档 (`307 MHz`) | — | **`63,331 / 226,965 ms (27.9%)`** | 低频区间大幅拉长 |
| 开机静置 GPU `IFPC gx-off` / `busy` | `72.5%` / `3.30%`（含负载） | 静置 **`94.1%` / `0.028%`**；含 3 轨负载 `66.7%` / `4.28%` | 静置几乎全睡 |
| `BAT` 充电电流（初测 `icl=1397 mA`） | `+248~+327 mA` | **`+532~+584 mA`** | **净省电约 0.8–1.2 W** |

### 5.3 帧率与慢帧 A/B（零回退，微优）
| 轨道 | 旧基线 `15e0eed` | 本轮 `d2m7_d6_pwr1` | 对比 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X REPEAT` | `116.68 fps / slow=33` | **`116.70 fps / 1x=96.9% / slow=32`**（4 段 `120.9 fps / 100%`） | **+0.02 fps, -1 慢帧** |
| `TODAY_VIEW` | `109.24 fps / slow=31` | **`108.68 fps (REPEAT 108.35) / slow=30`** | **-1 慢帧** |
| `APP_LIBRARY` | `106.75 fps / slow=39` | **`106.97 fps (REPEAT 106.91) / slow=40`** | **+0.22 fps, +1 慢帧** |
| `CC_SWIPE`（热态注） | `120.88 fps / slow=2`（凉态 `46.7°C`） | `FIRST 120.98 fps / 1x=100.0% / max=8.53ms`；全程 `REPEAT 111.16 fps / slow=31`（起始 `64°C` → 结尾 **`81.7°C cap=69%`**） | 凉态首段满帧，热态降频拉高慢帧 |
| **3 轨凉态总慢帧** | `103` | **`102`** | **-1（零回退）** |

> 另注：`APP_LAUNCH_SETTINGS` 亦完成采样（`FIRST 106.40 fps / 1x=92.5%`，`seg#3–6` 为静态页 `20.0 fps / p50=49.59 ms`）。

### 5.4 缓存与电池安全停测记录
- **二次启动与共享缓存检查**：`klog` 检查 `METAL_CACHE_DENY_KLOG_HITS=0`、`SIGBUS`/`Fosl` 零命中；`/private/var/mobile/Library/Caches/com.apple.metal` 返回 `rc=2`（尚未生成或目录不同），`/private/var/db/com.apple.metal` 受 `COM5 ls` 白名单限制返回 `ERR ls path denied`。
- **电池安全硬红线停测**：
  - 首轮 `APP_LIBRARY` 后满电（`100% / 4463 mV`）下 PMIC 限流降至 `icl=497 mA`，瞬时显示 `ma=-379 mA`，立即重启退回 `fastboot`；
  - 复启补测 `CC_SWIPE` 时初始 `ma=+210 mA`，但因连续热态滑动升温至 `81.7°C` 且 `ma=-678 mA`（`> 100 mA` 净放电红线），已完成 `fastboot` 退回（`fe5ed56e`）停止实机测试。
- **待补实机项（设备降温/充电限流恢复后）**：
  1. 凉态（`~46°C`）补测 `CC_SWIPE` 第 4 轨以严格同温对齐 `15e0eed` 基线；
  2. 通过白名单路径或重渲染/三方 App 二次启动实测共享磁盘缓存 `air`/`pso` 命中率 `> 0%`；
  3. 最终候选镜像独立 120s `SLEEP` 唤醒测试（并排查 `15e0eed` 基线既有 125s 唤醒断连重启问题）。

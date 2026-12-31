# UniXNU-nuwa

> **LLM / 自动化入口**：请先阅读 [llms.txt](llms.txt) 与 [docs/llm-build-and-flash.md](docs/llm-build-and-flash.md)（包含三仓布局、外部输入提取、构建、安全刷机与回退 Android 流程）。

**Xiaomi 13 Pro (`nuwa` / `SM8550`)** 的 UniXNU 板级配置、补丁、内核驱动与移植记录仓库。

## 分支与目标

- **`main`（默认活动分支）**：iOS 18.6.2 (`22G100` / `iPhone14,3` / `D64AP`)
- `ios-16.7.16-20h392`：iOS 16 历史冻结基线
- `feat/ios-27.0.1-24a446`：iOS 27 冻结基线

当前实机验收基线与 4 轨性能数据见 [docs/verification-ios18.md](docs/verification-ios18.md)，官方 14 区域移植状态真值见 [porting.toml](porting.toml)。

## 子系统支持状态（iOS 18.6.2 `22G100`）

| 子系统 | 状态 | 备注 |
| --- | --- | --- |
| 配置与引导 (`configuration` / `firmware`) | `device-verified` | `nuwa_ios18_defconfig`、`uefi-nuwa` (`nuwaPkg`)、自动 panic 摘要落回 `fastboot` |
| CPU / 调频 / 休眠 (`cpu`) | `device-verified` | 8 核在线、SM8550 EPSS DVFS、`2-strike BG CPUMON`、`PSCI mode=2` 125s 深度睡眠零重启 |
| 内存与 16K 页表 (`memory`) | `device-verified` | 原生 **`16 KiB CPU + 4 KiB SMMU`**（`MEM max=10154MB pg=16384/16384/16384 comp=2 kf=0x11060`），8 核 `smp=1` 稳定进桌面 |
| 存储与持久化 (`storage`) | `device-verified` | UFS 4.0 16/8 槽零拷贝 DMA、`poison=0/0/0`、`DATA st=2 er=0` |
| 显示与 120 Hz (`display`) | `device-verified` | `1284×2856` 20:9 满屏、真 120 Hz、`DISP cpy=0`、`slp_err=0`（#31 4 层直扫 ABI 已实证、因 3 项硬阻塞暂缓） |
| 触控、按键与马达 (`input`) | `device-verified` | ST FTM5 0 Hz 中断、双击亮屏、10 指防误触、`10.0 pt` 键盘内缩、`HAP525_HV` 精调 |
| GPU 与视频硬解 (`gpu`) | `device-verified` | Adreno 740 (`NativeMetal` `arm64e`)、`GPUL=679/0/0/0` 显存账本、LLCC、IFPC、多任务 NEON YCbCr、`QcomIris` VPU30 |
| Wi-Fi 与蓝牙 (`network`) | `device-verified` | `Ath12kWifi` 联网系统 App 在线、`BT st=2 drop=0` |
| 音频与音量记忆 (`audio`) | `device-verified` | 纯净 DSP-bypass + `NuwaAudioGuard.h`、双 CS35L41、冷启音量零跳变 |
| 电源、充电与电池统计 (`power`) | `device-verified` | `AppleSmartBattery` + `PerfPowerServices`（「设置 → 电池」正常显示）、BC1.2 `0x62` 实测 `6.86W`、旁路供电/80% 上限、`UCSI st=9`、`BAT upd=5/42` |
| 传感器 / 摄像头 | `implemented` | ADSP Sensors (`q190=1`)；`OV32C`/`S5KJN1` 暗场无纯绿帧无条纹 (`w0=f101010`)，待白天复验成片 |
| 蜂窝基带 (`cellular`) | `implemented` | SDX70 MPSS `glk=1`、16 MiB 分块映射、TFTP `tr=13/6/3 rm=0/3` 零 `/readonly/` 缺失（`m=3 om=ff/0`，待推 `ONLINE`） |

## 前置条件与快速命令

- **专有输入**：本仓不含任何固件、IPSW 或凭证，提取清单见 [proprietary-files.txt](proprietary-files.txt)。
- **规范校验**：
  ```bash
  python3 ../UniXNU-upstream/scripts/porting-record.py check --device .
  ```
- **标准打包入口**：
  ```bash
  scripts/package.sh --os ios-18.6.2-22G100 --check
  ```
- **CI 门禁与打包模板**：
  - Layer 1（自动门禁）：`.github/workflows/ci.yml`
  - Layer 2（`workflow_dispatch` 打包模板）：`.github/workflows/package.yml`
- **仅刷 `slot b`（严禁触碰 `slot a`）**：
  ```powershell
  powershell -ExecutionPolicy Bypass -File scripts\flash_nuwa_slotb.ps1 -Image .cache\vendor_boot_ios18_16k_rc6.img -WaitPort
  ```
- **回退 Android**：`fastboot set_active a && fastboot reboot`

## 长期参考文档

- [docs/2026-12-31-16k-wave4-codex-hardening-touch-boost-observation.md](docs/2026-12-31-16k-wave4-codex-hardening-touch-boost-observation.md) — Wave 4 综合攻坚（`#63` Codex P0/P1 清零与 TCS 保护、`#62` 温和触摸 Boost + 50% 半帧 Rush + 静置 `d1=499 MHz`、`#60` D7 解耦与共享 Metal 缓存跨启 `41.62%`、`#34` DWC3 两级自愈、`4 轨 REPEAT` 总慢帧 **`84`** 新低）

- [docs/2026-12-30-16k-ubwc-wifi-offload-opt-observation.md](docs/2026-12-30-16k-ubwc-wifi-offload-opt-observation.md) — 16K Wi-Fi 硬件校验和卸载、`spaceattributiond` 止损、SIGP 修复连续双启、`ubwc5` 凉态 4 轨（`HOME 114.25 / CC 114.46 / TODAY 95.54 / APP_LIBRARY 92.60 fps`）、`dpu-ubwc=2` `fsr=00000402` 与 `#58` `ubwc4` 复现实拍证据
- [docs/2026-12-30-16k-dpu-ubwc-gpu-opt-observation.md](docs/2026-12-30-16k-dpu-ubwc-gpu-opt-observation.md) — 16K DPU 9.0 UBWC 4.0 就绪（`ready=1 hbb=16 uerr=0`）、GPU `memstat_purge_caches()` 零锁主动回收、`ubwc1` 凉态 4 轨（`HOME 115.33 / APP_LIBRARY 92.88 fps`）、`NativeMetal@7b8620c` 与 `presentNotDue()` 审计结论
- [docs/2026-12-30-16k-opt-diag-observation.md](docs/2026-12-30-16k-opt-diag-observation.md) — 16K 通用性能优化与诊断落地（`#58` 根治连续双启、Shared Metal Cache 白名单含 `.idx.lock`/`.mtlb`、`opt2` 凉态 4 轨 `NUWABIN1`: `APP_LIBRARY 92.60 fps (+28.45%)` / `TODAY_VIEW 95.54 fps`、`COM5 stall`/`prof`、`WifiNet` `bg_throt=3`、`#44` 深审结论）
- [docs/2026-12-30-native-16k-observation.md](docs/2026-12-30-native-16k-observation.md) — 原生 `16 KiB CPU + 4 KiB SMMU` 实机验收（`rc6`、`gpu-owned-coherent=1`、真 32 KiB 栈、凉态 4 轨 `NUWABIN1`: `HOME 116.22 / CC 118.44 / TODAY 93.48 fps`、`BB om=134/3`）
- [docs/2026-12-30-wave1-3-observation.md](docs/2026-12-30-wave1-3-observation.md) — Wave 1–3 无人值守实机验收记录（`#53`/`#54`/`#51` 闭环、`#55` 熔断、`#15`/`#21`/`#22`/`#16` 状态）
- [docs/verification-ios18.md](docs/verification-ios18.md) — 实机验收基线与 4 轨 `NUWABIN1` 数据
- [docs/llm-build-and-flash.md](docs/llm-build-and-flash.md) — 构建、提取、刷机与排错指南
- [docs/nuwa-ios18-20x9-display-ui-geometry.md](docs/nuwa-ios18-20x9-display-ui-geometry.md) — `1284×2856` 20:9 UI 几何规格
- [docs/nuwa-ios18-camera-bringup-plan.md](docs/nuwa-ios18-camera-bringup-plan.md) — 4 镜头供电/GPIO/DTBO 规格
- [docs/nuwa-ios18-sensors-fastrpc-progress.md](docs/nuwa-ios18-sensors-fastrpc-progress.md) — ADSP Sensors FastRPC 诊断
- [docs/nuwa-ios18-appleid-nac-relay-20261227.md](docs/nuwa-ios18-appleid-nac-relay-20261227.md) — Apple ID / NAC Relay 方案

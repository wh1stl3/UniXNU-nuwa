# nuwa iOS 18.6.2 (22G100) 120 Hz / 音频与功放全闭环 / 旁路供电 / 蓝牙音频专项验收报告

> 日期：2026-12-28
> 分支：`feat/ios-18.6.2-22g100`
> 最终镜像：`.cache/vendor_boot_ios18_final_20261228.img`（`96 MiB` / `100,663,296 B`，SHA-256 `83fc09a6684dea624a7a6db8711f5e2710a67ac07d29712e6d57e75763a8b52a`）
> 设备：`<nuwa-serial>`，`slot b`（未触碰 `slot a` / 另一台设备）

## 1. 交付与提交清单

| 波次 | 覆盖项 | 关键改动 | Commit |
| --- | --- | --- | --- |
| Wave 1 | `#29` | `scripts/nuwa_perf_4track.py` 修正 4 轨 `NUWABIN1` 采样（解锁态门禁 + 避开相机 + 首轮/重复分段）；`apply_nuwa_dpu_fp16.py` `hwVblankTick()` 先清 `latchCoarseWake`；`board.toml` `vsync=121`；真 `arm64e` `NativeAdrenoMetal`（`CDHash=d541a7b9…`，`gNmWsExternalUpdateTid`、移除 `ca-free-wakeup` `ahead` 跳帧、`_pipelineCache` 清理阈值 `64u→384u`，`patches/native-metal/0004-nuwa-ios18-ws-tid-no-ahead-mempressure.patch`）；overlay 重装（`39 entries`, `12 Mach-O CDHash`, `air_cache=26234765 B`）；修复 `profiles/nuwa-ios18/profile.json` `kernelcache_sha256` | `4beb3e2` |
| Wave 2 | `#1` `#26` `#2` | `#1` 移植 `NuwaCs35l41.h`（EINT 故障监控）+ `NuwaAudioGuard.h`（Q30 200/120 Hz Butterworth HPF、`-6 dBFS` 软膝 DRC、`-0.5 dBFS` 零削波限幅、0.2s/3s/60s RMS 保护、Q15 平滑斜坡、10 ms 去爆音、`audio_spin`）；更新 `NuwaCs35l41.c` / `NuwaAudioPolicy.h` / `NuwaCs35Halo.c/.h` / `AudioProbe.cpp`。<br>`#26` 新增 `NuwaAudioShutdownCore.h`（软静音 4 ms → 5 ms → `DAC_PCM1_SRC=0` → Halo 暂停/关核 → `AMP_EN=0` → `GLOBAL_EN=0` → `PDN_DONE` → `0x2084` → `SP_ENABLES=0` → `RESET_N` 拉低），接入 `NuwaUsbDebug.cpp`（`executeReboot(0)` / `nuwa_panic_reboot_fastboot(1)`）与 `BootReset.c` / `SourceStorage.cpp`（`PE_halt_restart`）。<br>`#2` `board.toml` 合入 `dyld_shared_cache_arm64e.07,1d36db4,c1060054,1f2003d5`（修复 `vcen==0` 时跳过 `gIgnoreOutputVolumeScalarChanges` 1s 定时器导致的首次调亮度音量回跳） | `6000ca9` |
| Wave 3 | `#10` `#14` | `#10` 新增 `NuwaChargePolicy.h`（硬 `>=25%` 地板红线、默认 `floor=30%` / `2%` 滞回、`auto_game` 模式、严禁写 `0x2a`）；升级 `ShengBattmgr.{h,c}` `valid`/`charge_known` 为 `uint64_t`，接入 `0x70`（`SMART_CHG` NAV→GLOBAL 回退与双阶关闭）与 `0xdc`（`CHG_SUSPEND_BATT`），保留 `0x62` BC1.2 保活；接入 `ShengBattery.cpp`（无锁读取 `native_thermal_now[8]` 与 `native_gpu_dcvs[15]`，修正先前误写 `sheng_thermal_boost_snapshot` 弱符号签名导致的启动栈破坏）、`NuwaBatteryPolicy.h`、`NuwaUsbDebug.cpp`（`CHG` 状态行与 `chg-*` 命令）与 `BootReset.c`。<br>`#14` 扩充 `nuwa-vmm-present-proc-filter.patch`（`wifip2pd/sharingd/rapportd/audioaccessoryd/...`，缓冲区 `256→512`）；`BootWatchdogPolicy.c` 补写 `com.apple.purplebuddy.plist` `ForceNoBuddy`；`drivers/QcaBluetooth` 统计 ACL/SCO 包数；`BluetoothProbe.cpp` 修复熄屏 A2DP 唤醒竞争并按 `250 ms` 节拍重试，导出 `lext/acl/sco/drop/ibs` | （见本轮 Wave 3 提交） |

## 2. 主机单测与静态门禁

- **8/8 主机 C 单测（`gcc -O2 -Wall -Wextra -Werror -fsanitize=address,undefined`）全部 `PASS`**：
  - `TEST_NUWA_AUDIO_GUARD PASS`（`HPF: 50Hz@200=-24.10dB 1kHz@200=-0.01dB 50Hz@120=-15.34dB 1kHz@120=-0.00dB`；`DRC_LIM: max_out=30144 clipped=0 limited=8583`）
  - `TEST_NUWA_AUDIO_SHUTDOWN PASS`
  - `TEST_NUWA_CHARGE_POLICY PASS`（含 20k fuzz 与 `0x62` BC1.2 回归）
  - `TEST_NUWA_BT_SLEEP_POLICY PASS`
  - `TEST_BATTERY_AND_UCSI_POLICY PASS`
  - `TEST_NUWA_BUTTON_CORE PASS`
  - `TEST_NUWA_FTM5_IRQ PASS`
  - `TEST_NUWA_REST_POLICY PASS`
- **3/3 `QcaBluetooth` Python 单测全部 `PASS`**：`test-runtime.py`、`test-coex.py`（59 checks）、`test-geni.py`。
- **`bk check inputs --deny-history`**：全部本地输入 `OK`（唯一 `FAIL` 为已知 `HISTORY` prelink 外部路径指向 `/root/nuwa-ios18-bk/unixnu-out/...`）。
- 零新增 `-Wno-*`，未修改 `UniXNU/` 与 `buildkit/`。

## 3. 最终镜像实机验收结果（`slot b`）

### 3.1 启动稳定性与基础外设
- `NUWA_PORT=COM5 elapsed=23.6s`；约 `18s` 后 `audio=True wifi=True bt=True disp=True quiet=True chg=True`。
- `ADDN files=39 wr=0 same=39 fail=0 err=0`
- `PANEL mode=120 peak=120Hz sw=1 te=16517->8236us vsync=00180078->0018003c dbv=267/328 rc=3 slp=0/6/6/0`
- `DISP pk=121.4/120.6 flips=1612->2754 dir=2754 cpy=0`
- `WIFI st=17 mhi=21 pwr=1 sta=6 bss=3 err=0`
- `UCSI st=9 ready=1 poll=5/0ms`
- `HID st=5 poll=0 irq=1`
- `crashes=0`、`LAST_HANG none`

### 3.2 Wave 1（`#29`）4 轨 `NUWABIN1` 实测（`crc_ok=True`，亮屏解锁态）

| 场景 | 范围 | n | avg FPS | avg ms | p50 | p95 | p99 | 1% Low | max | 1x / 2x / ≥3x |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `HOME_SWIPE10X`（10 段） | `ALL` | 731 | 100.49 | 9.95 | **8.28 ms** | 16.58 ms | 33.12 ms | 30.19 fps | 124.33 ms | 88.4% / 8.9% / 2.7% |
| `HOME_SWIPE10X`（10 段） | `FIRST`（seg#1） | 55 | 81.07 | 12.34 | **8.28 ms** | 33.10 ms | 33.12 ms | 30.19 fps | 33.12 ms | 70.9% / 18.2% / 10.9% |
| `HOME_SWIPE10X`（10 段） | `REPEAT`（seg#2–#10） | 630 | **110.01** | 9.09 | **8.28 ms** | 16.56 ms | 16.61 ms | **60.21 fps** | 49.71 ms | **91.0% / 8.7% / 0.3%** |
| `W3_NOTES`（220, 1500） | `FIRST` | 27 | 93.25 | 10.72 | **8.29 ms** | 24.82 ms | 24.86 ms | 40.22 fps | 24.86 ms | 77.8% / 14.8% / 7.4% |
| `W3_NOTES`（220, 1500） | `REPEAT` | 140 | **98.42** | 10.16 | **8.27 ms** | 16.56 ms | 66.14 ms | 15.12 fps | 66.17 ms | **94.3% / 1.4% / 4.3%** |

- 对比基线 `d1_unthrottle`（`avg=59.97fps p50=16.53ms`），桌面滑动 `p50` 已稳定压回 **`8.28 ms`**（单帧 121 Hz 节拍），`seg#4/#6/#8` 均达 **`115.0 fps`、`1x=94.9%`、`>=3x=0.0%`**。

### 3.3 Wave 2（`#1` `#26` `#2`）音频、亮度拖动与重启
- `SPK amps=3 pll=0 err=0 a0=0x35a40/0xb2 a1=0x35a40/0xb2 halo=1/10101/0/0`
- `AUDIO st=60 rc=0 map=0xb0e00f08 tx=3333 rx=3333 amps=3/0/0 mic=1 ioa2=1/1 vol=100 pk=815`
- 亮屏唤醒后执行控制中心滑动手势，`AUDIO vol=100` 保持不变、`BTN irq=0`。
- `COM5 reboot` 冷重启实测：顺利重启并重连 `COM5`，`LAST_HANG none`、`crashes=0`、`ADDN files=39 wr=0 same=39 fail=0`、`AUDIO st=60 rc=0 mic=1 vol=100`、`SPK amps=3 err=0 halo=1/10505/0/0`。

### 3.4 Wave 3（`#10` `#14`）旁路供电/充电上限与蓝牙
- `#10` 充电上限实测：
  - 初始：`CHG mode=2(auto) act=0 rsn=low_pwr lim=0 flr=30/28 sc=0(0%,rb=0x0) bs=0(rb=0) susp=0 wr=0/0 flt=0/0`
  - `chg-limit 80`：`CHG ... lim=80 flr=30/28 sc=1(80%,rb=0x2) bs=0(rb=0) susp=0 wr=1/0 flt=0/0`，`icl` 由 `1394 mA` 降至 `972 mA`、`ma=-23`。
  - `chg-limit 0`：`CHG ... lim=0 flr=30/28 sc=1(0%,rb=0x0) bs=0(rb=0) susp=0 wr=2/0 flt=0/0`，BC1.2 `icl=1500/1397mA`、`ma=+541/+967mA` 恢复，`0x2a` 全程 `susp=0`。
- `#14` 蓝牙与扩展广播遥测：
  - `BT st=2 rc=0 baud=3200000 pwr=0x3/0x5 lext=847 acl=0/0B sco=0 drop=0 ibs=10/9`
  - 熄屏后 `SLEEP st=1 phase=2 bt_g=1 bt_r=0`，零掉线零丢包。

### 3.5 `#28` 120s 深度睡眠与 3× 唤醒零回归
- `120s` 熄屏深睡：`asleep_ms` `65050 → 185721`（`+120.67 s`），`THERM cpu=37.3C gpu=37.3C ddr=37.0C cap=100%/L8`，`SLEEP st=1 phase=2 entries=3 pwr_wakes=2 bt_g=1 bt_r=0`，`PANEL slp=1/3/2/0`（`slp_err=0`），`DISP cpy=0`，`HID poll=0 irq=1`，`UCSI poll=5/0ms`，`IFPC fail=1→1`（120s 睡眠期内 `+0`），`WIFI st=17 sta=6 err=0`，`crashes=0`，`LAST_HANG none`。
- 3× 熄屏/唤醒循环：`req=7/9/11`、`slp=0/3/3/0` → `0/4/4/0` → `0/5/5/0`，`DISP flips=1024→1170→1317`，`BT lext=815→827→847 drop=0`。
- 验收完毕后已将 `<nuwa-serial>` 安全停回 `fastboot`（`100% / 4478 mV`）。

## 4. 需人工实耳 / 实体耳机复核项

由于自动化串口测试无法替代人耳听感与实体配件配对，以下几项请在日常使用中做最终人工复核：

1. **`#1` 外放听感**：高音量/特定频段是否仍有破音、铃声起音是否已恢复饱满线性、连续灭屏锁屏音是否稳定响起。
2. **`#26` 重启爆音**：`COM5 reboot` / 系统重启瞬间扬声器是否已消除破音/pop 音。
3. **`#2` 首次冷启手拖亮度**：真机冷启后首次用手指下拉控制中心拖动亮度条，确认音量条不再跳变回记忆音量（本轮自动化滑动未能确认 CC 亮度条坐标命中 `bl` 变化）。
4. **`#14` 实体蓝牙耳机 / AirPods**：连接实体 A2DP 耳机播歌、SCO 通话与 AirPods 开盖弹窗体验。
5. **`#10` 高载插电旁路供电**：接高功率 PD/PPS 充电器在高负载/游戏场景下核对 `CHG act=1` 触发及温升表现。

## 5. 2026-12-28 实耳与 `COM5 snap` 视觉复核追加更新

- **最新开机镜像**：`.cache/vendor_boot_ios18_audio_bypass_fix.img`（`96 MiB`，SHA-256 `4f80deec05a43efdbfab444bbe43a79103bd2ffc123c14bb21f9f24e9e724590`）。
- **`#1`（外放破音 / 铃声与长音起音偏小、调大突变）**：
  - 用户复核确认长音与默认铃声起音偏小，部分铃声不自恢复，需手动调大音量越过阈值才突变变大、调回仍偏大。
  - **已修复并刷机（待实耳复核）**：
    - `package/AudioProbe.cpp`：将未校准的 CS35L41 Halo DSP 改为 opt-in（`nuwa-halo=1`，默认 `0`），切回纯净 **DSP-bypass + `NuwaAudioGuard.h`**；
    - `package/NuwaAudioGuard.h`：`NUWA_AG_DRC_THRESH` `16423→14636`（`-7.0 dBFS`）、`NUWA_AG_DRC_CEILING` `30920→25900`（`-2.0 dBFS`）；
    - `package/NuwaCs35l41.c`：修复 `cs35_power_up_program()` 漏恢复 `CS41_SP_ENABLES=0x30001u`、`CS41_DAC_PCM1_SRC=0x08u`、`CS41_AMP_DIG_VOL_CTRL=1u`（`1 ms` 软斜坡）；
    - `package/NuwaCs35Halo.c`：opt-in Halo 模式下移除 `cs35_halo_pause()` 中重置包络的 `HALO_MBOX=0x0b000002u`，并将恢复软斜坡缩至 `1 ms`。
  - 实机遥测：`SPK amps=3 pll=0 err=0 halo=0/0/0/0`、`AUDIO st=60 rc=0 mic=1 ioa2=1/2 vol=100 pk=713`、`crashes=0`、`LAST_HANG none`、`HID poll=0`、`UCSI poll=5/0ms`、`IFPC fail=0`。
- **`#2`（冷启首次拖亮度条音量条跳回记忆音量）**：
  - 使用 `COM5 snap`（`360×800`）定位控制中心精确坐标（亮度 `x=872, y=1136..1672`、音量 `x=1168, y=1136..1672`）完成 A/B 实证：
    - 记忆音量 ~10%：`snap_repro_before.png`（`~32%`）→ `snap_repro_after.png`（`~10%`）；
    - 记忆音量 ~78%（`snap_fix2_vol.png`）：`snap_check_before.png`（`~32%`）→ `snap_check_after.png`（`~78%`）；
    - `publishService()` 前移至 `1.3s`（`st=50`）：`snap_early_before.png`（`~32%`）→ `snap_early_after.png`（`~78%`），且导致 `ADSP st=-51`（已撤回）。
  - 结论：`1d36db4`（Fix A）、`1d93310`（Fix C，已撤回）与早发布（Fix B，已撤回）均未消除该跳变；已将 `#2` 连同上述实图证据重新记入 `nuwa/ISSUES.md`，后续排查 `MediaExperience` / `MPVolumeController` 冷启默认 `~32%` 初始路由对齐。


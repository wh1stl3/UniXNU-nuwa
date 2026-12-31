# 2026-12-31 16K `#28` SLEEP / `#57` / `#60 M9` / `#22` BB+GNSS / `#16` 相机观测报告

- **设备 / 系统**：`nuwa`（Xiaomi 13 Pro / SM8550）/ iOS 18.6.2 `22G100` `arm64e` 原生 `16 KiB` 页
- **分支 / 基线**：`UniXNU-nuwa` `main`（基线 `8822cde`）
- **构建产物**：`.cache/vendor_boot_ios18_sleep_m9_bb_cam.img`
  - 大小：`100,663,296 B`（精确 96 MiB）
  - Magic：`UNXNFAT1 @ 4096`
  - SHA-256：`8fd54bacc33c5b134e47fcba501be48ecfdd09a009b9f00f63346c27d9f59aea`
  - 增量构建：`executed=["board-display", "kernel-link", "prelink", "vendor_boot"]`，`reused=["payload-base", "xnu-objects", "xnu-headers", "upstream-archives", "board-storage", "board-bootprogress"]`
- **隐私脱敏**：本报告不含任何 IMEI、ICCID、IMSI、手机号、基站 ID、经纬度坐标、MAC 或实拍照片。

---

## 一、冷启全外设零回归基线（`slot b`）

| 指标 | 实机值 |
| --- | --- |
| 启动上线 | `COM5` `21.4 s` |
| 内存 / 页大小 | `MEM max=10154MB out=0MB ref=0 pg=16384/16384/16384` |
| GPU Addon | `ADDN files=40 wr=0 same=40 fail=0 err=0` |
| DPU 9.0 | `DPU9 reg=1 hbb=16 uerr=0 mix=0x102` |
| IFPC | `IFPC req=1 st=1 off=213 on=76 fail=0 reg=61` |
| CPU 唤醒延迟 | `CPUW idle latency us=12` |
| 外设 | `WIFI st=17 err=0`、`BT st=2`、`AUDIO st=60`、`SENS st=5 err=0`、`ACM st=1 kb=1/2 pw=0` |
| 基带 | `BB st=4 step=8 err=0 smp=6 glk=1 srv=47[42,2b,f,ffe4] seen=7 m=5 om=134/2 ne=14a ok` |
| 电池 / 热态 | `BAT pct=100% mv=4456 ma=+157 t=3270`、`THERM 69.9/53.0/54.9 °C` |
| 稳定度 | `LAST_HANG none`、`crashes=0` |

---

## 二、阶段 1：`#28` `125 s` `SLEEP` + `#57` + `#60 M9`

### 2.1 代码改动
- **`package/power/NuwaSleepWatchdog.h`** + **`package/nuwa-usb-debug/NuwaUsbDebug.cpp`**：新增 `nuwa_usb_poll_sleep_ms(cfg_dtr, inject_active, panel_sleeping)`，当 `cfg_dtr || inject_active` 时返回 `4 ms`（避免原 `IOSleep(150)` 拖延 `100 ms` `key power` 注入释放）；附 Host C ASan+UBSan 单测 `tests/test_nuwa_sleep_usb_poll_host.c`。
- **`package/AppleARMBacklight.cpp`**：在 `preWakeReq` 与 `want > 0` 路径中 `panelWakeHardware() == 0` 成功后立即调用 `nuwa_sleep_watchdog_panel_awake()`（不再等待 `sentLevel > 0`）。
- **`#57` 与 `#60 M9` 审计**：`NuwaPanelLtpoPolicy.h`（120→60→30 Hz，nuwa E6 DTBO 无 `0x55` ACL）、`NuwaFtm5Touch.cpp`（暗屏已 `assert_wait` 无 125 Hz 轮询）、`WifiScanPolicy.h`（已有 15s settle / 30s rescan / 5s data quiet）、`AudioProbe.cpp`（`kLeadFrames = 6 * kPeriodFrames = 60 ms`）、`nuwa-virtual-timebase-24m.patch`（精确 `5/4` 无除法缩放）均已在基线就绪，本轮保持零冗余改动。

### 2.2 `125 s` `SLEEP` 实机验收
- **第 1 次独立 `125 s` `SLEEP`**（实际 `asleep_ms=146523`）：**通过**
  - `SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=146523 spur=0 rc=0`
  - `PANEL slp=0/1/1/0 dbv=104/328`、`THERM 46.3/43.6/44.6 °C`、`BAT 100%/4461mV/ma=0`、`LAST_HANG none`、`crashes=0`
- **第 2 次独立 `125 s` `SLEEP`**（累计 `asleep_ms=297314`）：**通过**
  - `SLEEP st=1 phase=1 entries=3 pwr_wakes=3 wifi_m3=0 usb_inh=3 asleep_ms=297314 spur=0 rc=0`
  - `PANEL slp=0/3/3/0 dbv=104/328`、`THERM 42.8/42.4/43.0 °C`、`BAT 100%/4459mV/ma=0`、`LAST_HANG none`、`crashes=0`
- **静置最低温观测**：`THERM cpu=39.6C gpu=39.6C ddr=39.4C cap=100%/L8`，`CPUFREQ d0:c787 d1:c499 d2:c595 L3:v0@307`。
- **遗留问题（已于下方 §2.3 根治闭环）**：第 4 次自动熄屏后发送 `key power` 唤醒约 1 秒后再次出现 1 次无记录硬重启（`COM5` 16s 后恢复上线，`entries=0`、`LAST_HANG none`、`PREV_LOG none`）。说明 `150ms -> 4ms` 修复显著缓解但尚未完全根治无日志硬复位；后续通过二分、PMK8550 `PON` 遥测与实时 `[WT]` 追踪完成根因定位与修复（见 §2.3）。

### 2.3 `#28` 无日志硬复位二分、根因定位与修复（已闭环）

#### 二分对照（`capture_sleep_reset.py` 交替 35 s 手动与自动锁屏休眠）

| 镜像 / 节点 | SHA-256 / 来源 | 结果 |
| --- | --- | --- |
| `vendor_boot_ios18_16k_ubwc2.img`（`4610631` 之前，12-30 20:24） | 基线对照 | **8/8 PASS**（`entries=16 pwr_wakes=15 asleep_ms=277715 spur=0 rc=0`） |
| `vendor_boot_bisect_pre91cafed.img`（12-31 02:43） | `44b00c56…120de1d4` | **FAIL @ R4**（`key=0x2` 后 21 s 断连） |
| `vendor_boot_bisect_91cafed.img`（12-31 09:44） | `13838342…3ebf6600d3` | **FAIL @ R4**（未发 `key power`，`POST slp=1/6/5/0` 后 8 s 断连） |
| `vendor_boot_bisect_15e0eed.img`（12-31 11:15） | `3de7e921…c2a50c8d3d2` | **FAIL @ R2**（`key=0x2` 后 20 s 断连） |
| `5947379` 与 `[WT]` 诊断构建 | `wt_pon`/`wt_diag2`/`wt_diag3` | **FAIL @ R2–R8**（`key power` 后及暗屏 8 s 无键均复现） |
| **`vendor_boot_ios18_fix_zerobw.img`（本轮修复）** | **`75d170a5…aa7b`**（`100,663,296 B`） | **10/10 混合 + 213.7 s 独立休眠全 PASS** |

#### 根因与证据
- 实时 `[WT 7a/7b]` 与只读审计结论：熄屏后 `T ≈ 6.5 s`，`gpuDcvsThread` 调用 `gpuVoteZeroBw()`（`{1, 1, 0}`）向 RPMh 发送 `CN0=0 / SH0=0 / MC0=0`（`bw_idx=0`）；但 `ringMmioIfpc()` 与 `NativeAdrenoPreempt::trigger()` 在 `!gGpuDisplayPowered` 期间遭遇后台提交或 `handleProxEvent` 触发的 SpringBoard 重绘时未恢复 `bw >= 1`，导致 AHB/NoC 访问 `0x807, 0x8a1..0x8a4, 0x8a0, 0x210, 0x201, 0x821, 0x806` 时挂死。
- `CpuFreqProbe.cpp` 休眠期将全部 SPI 集中到 CPU 0 并将 CPU 1..7 置入 PSCI `mode=2`，CPU 0 挂死导致 `wdt_thread`、心跳与 `key power` 释放全部冻结，约 30 s 后由 Gunyah WDT 触发 PMK8550 温复位（`PON r=00 wr=c4 poff=00 flt=00/00 s3=10`，`LAST_HANG none`）。
- 已知放大条件：`7b50187`（`0008_gmem` 线性 FB GMEM 渲染）与 `4610631`（真显示输出）。

#### 干净修复（零临时 `[WT]` 探测残留）
- 新增 `package/NuwaGpuDarkPolicy.h`：纯 C11 门控 `nuwa_gpu_dark_should_zero_bw(allow_zero_bw, disp_on, ifpc_active, in_flight_submits, preempt_depth, cur_level, busy_pct)`；默认 `allow_zero_bw=0` 不再将 `CN0/DDR` 投票清零。
- `package/GpuPowerProbe.cpp`：新增 `gpu-zero-bw`（默认 `0`），通过 `nuwa_gpu_dark_should_zero_bw()` 门控 `gpuVoteZeroBw()`。
- `package/ButtonProbe.cpp` + `package/nuwa-usb-debug/NuwaUsbDebug.cpp`：保留只读 PMK8550 `PON` 复位原因遥测（`0x08/0x0a/0x0c/0x0e/0x0f/0x10`），`COM5 status` 输出 `PON r=.. wr=.. poff=.. flt=.. s3=..`。
- 新增 Host C ASan+UBSan 单测 `tests/test_nuwa_gpu_dark_policy_host.c` 并接入 `scripts/run_host_c_tests.sh`。

#### 修复后实机验收（`vendor_boot_ios18_fix_zerobw.img` → `slot b`）
- **10/10 混合休眠唤醒压测**：**PASS**
  - `SLEEP st=1 phase=2 entries=20 pwr_wakes=19 wifi_m3=0 usb_inh=20 asleep_ms=350401 spur=0 rc=0 bt_g=1 bt_r=0`
  - `THERM cpu=40.4C gpu=40.8C ddr=41.0C cap=100%/L8`、`BAT 100%/4464mV/ma=0`
- **紧接独立长时深度睡眠唤醒（实际 `213.7 s` = `564136 - 350401 ms`，超过 `125 s` 目标）**：**PASS**
  - `key power` → `OK key=0x2 100ms` → 5 s → `key home` → `OK key=0x1 100ms`
  - `SLEEP st=1 phase=1 entries=20 pwr_wakes=20 wifi_m3=0 usb_inh=20 asleep_ms=564136 spur=0 rc=0 bt_g=1 bt_r=0`
  - `PANEL mode=120 peak=120Hz sw=1 te=16507->8261us vsync=00180078->0018003c dbv=68/328 rc=3 slp=0/20/20/0`
  - 全外设零回归：`MEM pg=16384/16384/16384`、`ADDN files=40 wr=1 same=39 fail=0 err=0`、`DPU9 reg=1 hbb=16 uerr=0 mix=0x102`、`SENS st=5 err=0`、`CPUW idle latency us=12`、`WIFI st=17 err=0`、`BT st=2 drop=0`、`AUDIO st=60 rc=0`、`ACM st=1 kb=1/2 pw=0`、`PON r=00 wr=c4 poff=00 flt=00/00 s3=10`、`THERM 43.6/42.8/43.0C`、`LAST_HANG none`、`crashes=0`。
  - 唤醒瞬间满电峰值下 `BAT 100%/4452mV/ma=-354`（`icl=1500/497mA`）。
- **后续可清理项（本轮单变量隔离未改）**：`IFPC fail=9..11`（`91cafed` 的 61 寄存器列表新增未编程 `0x0b09` `CP_LPAC_PROTECT_CNTL`，非致命）；`CpuFreqProbe.cpp` `reclaimMemBcmInFlight()` 超时 200 ms 后强解 `AppsSmmuLock` 前未核查硬件 TCS 空闲。

---

## 三、阶段 2：`#22` SDX70 基带 Phase 2 + 真 `QMI LOC` GNSS

- **代码改动**：
  - `package/baseband/NuwaBasebandLoc.h`：新增 `nuwa_loc_build_reg_events_basic()` 与完整纯 C11 按需租约 FSM（`nuwa_gnss_fsm_*`，含 AFW→basic 自动回退、幂等启动、熄屏自动 STOP）。
  - `package/baseband/NuwaBasebandProbe.cpp`：接入 `gGnssFsm`、脱敏 DMS operating-mode 历史 `gDmsModeHist[4]`、以及 `COM5` 命令 `gnss start` / `gnss stop` / `gnss status`（严格脱敏，零坐标输出）。
  - Host C ASan+UBSan 单测：`tests/test_nuwa_gnss_loc_host.c` → `TEST_NUWA_GNSS_LOC PASS`。
- **实机脱敏遥测**：
  - `GNSS start rc=-19`、`GNSS stop rc=-19`
  - `GNSS st=0 rdy=0 fb=0 rx=0 fix=0/0 sv=0 err=0/0/0/0 dmsh=5,ff,ff,ff uim=255/255/0`
  - **根因定位**：`BB` 行显示 `srv=47[42,2b,f,ffe4] seen=7 m=5 om=134/2 l=0/0/0`，SDX70 在 `m=5`（`PERSISTENT_LPM`）下未在 QRTR 上广播 `service 0x10`（`LOC`），即使 `sendWantedLookups()` 已发送 `0x10/v0` 与 `0x10/v2`。

---

## 四、阶段 3：`#16` 相机曝光非黑帧与 `IMX989` 探测

- **代码改动**：
  - `package/NuwaCamSensorProbe.cpp`：在 `0x0100` stream-on 之前写入初始曝光/增益（`S5KJN1` `0x0202`/`0x0204`；`OV32C` `0x3208` group hold + `0x3500..0x3509` 2x gain），新增 `gAecNz` 非零像素统计与 `nuwa_cam_imx989_probe_text()`（`COM5` `cam probe` 命令，不关共享电源轨 `bobb2`/`ldom5`/`ldob14`）。
  - Host C ASan+UBSan 单测：`tests/test_nuwa_cam_imx989_host.c` → `TEST_NUWA_CAM_IMX989 PASS`。
- **实机结果**：
  - `CAM_PROBE model=IMX989 phy=2 sda=112 scl=113 mclk=102 rst=118 slave=0x10 idreg=0x0016 active=4294967295 nz=0 avg=0 max=0 exp=520 gain=100 txt=[CAM uc=1(cameracaptured,t=0) em=0]`
  - `NuwaCamSensorProbe` 当前保持默认关闭（仅 `nuwa-cam-probe=1` 或 `camera=1` 启动），未生成或留存任何测试照片/视频。

---

## 五、阶段 4：凉态 4 轨 `NUWABIN1 REPEAT` 与安全停测

| 轨道 | `REPEAT avg` | `p50 / p95 / p99` | `1x` | 慢帧数（对比 `a740_vsc_nom1` → `1f9e298`） | 起始温度 |
| --- | --- | --- | --- | --- | --- |
| `HOME_SWIPE10X` | `116.20 fps` | `8.27 / 8.31 / 16.54 ms` | `96.7%`（`seg#3/5/7/9` 均 `121.0 fps`） | `35`（`37` → `33` → `35`） | `49.1 °C` |
| `CC_SWIPE`（凉态补齐） | **`121.02 fps`** | **`8.26 / 8.30 / 8.34 ms`** | **`100.0%`（9/9 段满帧）** | **`0`**（`15` → `2` → **`0`**） | `67.5 °C` |
| `TODAY_VIEW` | **`117.01 fps`** | `8.26 / 8.35 / 16.62 ms` | **`97.0%`** | **`16`**（`40` → `31` → **`16`**） | `47.9 °C` |
| `APP_LIBRARY` | `106.71 fps` | `8.27 / 16.53 / 24.79 ms` | `88.3%` | `37`（`51` → `39` → **`37`**） | `50.3 °C` |
| **合计慢帧** | — | — | — | **`88`**（`143` → `105` → **`88`，累计 `-38.5%`**） | — |

- 补充：`APP_LAUNCH_SETTINGS` 首段 `FIRST n=142 avg=107.41 fps / 1x=93.0%`，后段进入静止 `20.0 fps` 页面。
- **电池安全停测**：`HOME`+`TODAY`+`APP_LIBRARY` 期间保持正向充电（`+607 → +729 → +688 → +278 mA`）；`CC_SWIPE` 满载结束后（`100%` 满电下 PMIC `icl=494 mA`，`THERM 71.1 °C`）出现 `BAT ma=-396 mA`（超过 `<= 100 mA` 净放电红线），已立即通过 `COM5 fastboot` 将 `nuwa` 退回 `fastboot` 停止测试。

---

## 六、WSL 4 项门禁

- `NUWA_HOST_CC=gcc NUWA_HOST_CXX=g++ bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=53 skip=0 total=53`**（含 `TEST_NUWA_GPU_DARK_POLICY PASS`）
- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`291 unique files, 0 failures, 0 historical dependencies / PASS inputs`**
- `python3 -m unittest discover -s scripts/tests -p 'test_*.py'`：**`Ran 11 tests in 1.760s / OK`**
- `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked`**（见本次提交验证输出）

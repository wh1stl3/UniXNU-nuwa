# 2027-01-02 — nuwa 16 KiB Wave 8 轮询/同步等待审计改造与性能/发热/功耗优化实测报告

> **基线镜像**：`out/current/vendor_boot-0.bin`（精确 **`100,663,296 B`**，96 MiB，`UNXNFAT1 @ 4096`，SHA-256 `91c136bf8ba322d80e69460e9a9ee4739fc7cc24ff0f86c0747f98ea7b87c6d7`）  
> **设备与槽位**：`nuwa`（Xiaomi 13 Pro / SM8550，`slot b`，iOS 18.6.2 `22G100` 原生 `16 KiB CPU + 4 KiB SMMU`）  
> **核心结论**：**4 轨 `REPEAT` 总慢帧降至 `82`（基线 `109`，优于 Wave 4 历史新低 `84`），`CC_SWIPE` 保持 `121.06 fps / slow=0`；`IOUserHIDEventDriver.cpp:1943` 刷屏 `96 -> 2`（`-97.9%`）；DWC3 硬件中断 SPI `0x85`（INTID `165`）上线 `irq=1/1261/2/0` 零风暴；30 s 亮屏静置 `tmr` 中断 `-16.9%`、`sgi` `-11.1%`；42 s 深度休眠 `SLEEP spur=0 rc=0`、`USB_REC l1=0 l2=0`、`crashes=0`。**

---

## 一、全仓编译源文件轮询 / 同步调用 / 同步等待 4 档审计表

基于 `profiles/nuwa-ios18/profile.json` 实际参与编译的 **222 个文件 + 7 个目录输入** 扫描（已排除未编译旧文件如 `package/power/NuwaBacklight.cpp`、`package/bluetooth/NuwaBluetoothProbe.cpp`）。

| 档位 | 模块 / 文件 | 命中特征 | 审计结论与改造动作 |
| --- | --- | --- | --- |
| **Tier 1 (热路径高频)** | `package/nuwa-usb-debug/NuwaUsbDebug.cpp` | `IOSleep(nuwa_usb_poll_sleep_ms)` 主循环轮询 + `GEVNTSIZ[31]` 屏蔽 IRQ | **已改造**：新增纯 C11 `NuwaDwc3IrqCore.h`（风暴保护 + 丢唤醒守卫 + `nuwa-usb-irq=0` 回退），接入 GICv3 SPI `0x85`（INTID `165`）+ `assert_wait_timeout`/`thread_block` 事件驱动，`logRingPush` 释放锁后唤醒 |
| **Tier 1 (热路径高频)** | `drivers/ShengHidInput/NativeHidInput.cpp`（via `ShengHidInput-nuwa-edge.patch`） | `touchDescriptor[]` 缺 `Contact Count Maximum` 致 `IOUserHIDEventDriver.cpp:1943` 每次触摸刷屏；`tick()` 1 Hz 周期定时器 | **已改造**：补充 `Contact Count Maximum` (`0x55`, max 10) Feature 项 + 事件驱动绑定后停用 1 Hz 空闲定时器；刷屏 `96 -> 2`（`-97.9%`） |
| **Tier 1 (热路径高频)** | `package/GpuPowerProbe.cpp` | `heartbeat()` 每 2 s 重复调用 `PE_parse_boot_argn` 与无条件 `ifpcKeepaliveAcquire()`；`gIfpc.lock` 持锁等待 | **已改造**：缓存 `diagOrBanner` 启动参数，非诊断态周期拉长至 `10 s`，GX 已关闭时跳过 `ifpcKeepaliveAcquire()`；保留 `0x0b09` 与 `#63` 守卫不动 |
| **Tier 1 (热路径高频)** | `package/CpuFreqProbe.cpp` | `gGovWakeSeq` + `gGovWantInputWake` + `gDisplayPowered` + `reclaimMemBcmInFlight()` | **已确认健康**：已采用无锁 `kick` 序列号、暗屏休眠守卫与 `#63` TCS 空闲保护 |
| **Tier 1 (热路径高频)** | `patches/components/ShengUfs-nuwa-async-queue.patch` | `IODelay` / `thread_block` / `IOLock`（async queue） | **已确认健康**：已走 IRQ 完成 + 有界自旋 + async queue |
| **Tier 1 (热路径高频)** | `package/NuwaFtm5Touch.cpp` | GPIO IRQ (`irqMode=1`) + `thread_block`；`2/4 ms` 仅作 fallback | **已确认健康**：实机 `HID poll=0 irq=1` 零误退轮询 |
| **Tier 2 (亮屏静置周期唤醒)** | `package/AppleARMBacklight.cpp` | `IOTimerEventSource` / `setTimeout` / `thread_block` | **已复核**：保持 `#47` 平滑背光渐变不破坏 |
| **Tier 2 (亮屏静置周期唤醒)** | `package/ThermalProbe.cpp` | `thread_block` + `assert_wait_timeout`（暗屏 `5000 ms`） | **已事件驱动**（含 `nuwa_thermal_display_power` 唤醒序） |
| **Tier 2 (亮屏静置周期唤醒)** | `package/ShengBattery.cpp` | `IOTimerEventSource`（`rfsh=60000 ms`、UCSI 按需） | **已合理**（60 s 刷新低开销） |
| **Tier 2 (亮屏静置周期唤醒)** | `package/baseband/NuwaBasebandProbe.cpp` | `thread_block` + `waitEvents`（稳态 `60000 ms`） | **已事件驱动** |
| **Tier 2 (亮屏静置周期唤醒)** | `package/sensors/NuwaSensorProbe.cpp` | `thread_block` + `nuwa_sensor_hid_poll()` | **已事件驱动** |
| **Tier 2 (亮屏静置周期唤醒)** | `package/BluetoothProbe.cpp` | `IOSleep` / `IODelay` / `thread_block` | **已复核**：严守 Wave 5 `#68` 生命周期 |
| **Tier 2 (亮屏静置周期唤醒)** | `package/HidInputProbe.cpp` | `digitizerPairGuard` 2 ms（注册后 +10 s 自动退出） | **冷启有限窗口**，已自动退出 |
| **Tier 3 (持锁/SCM 阻塞)** | `package/AdspProbe.cpp` / `package/AudioProbe.cpp` | `qcom_scm` `EBUSY` `IOSleep(10)` + `IOLock` | **已用 IPCC 共享 IRQ (`SPI 229`)**；保持 `#1` 软淡入零破音 |
| **Tier 4 (冷启一次性)** | `WifiProbe.cpp`, `WifiNet.cpp`, `NuwaCamSensorProbe.cpp`, `NuwaPanelProbe.cpp`, `NuwaHapticsProbe.cpp`, `NuwaFlashProbe.cpp`, `NuwaVideoProbe.cpp`, `SourceStorage.cpp`, `ButtonProbe.cpp`, `ShengSleep.cpp`, `NuwaRtcPersist.cpp`, `BootProgress.c`, `BootLog.c` | 固件加载、I2C/SPMI/PHY 初始化、按键/休眠事件线程 | 安全跳过（不盲改初始化时序） |

---

## 二、核心改动清单

1. **DWC3 GICv3 SPI `0x85`（INTID `165`）事件驱动（Direction A）**：
   - 新增纯 C11 状态机 `package/nuwa-usb-debug/NuwaDwc3IrqCore.h` 与 ASan+UBSan 单测 `tests/test_nuwa_dwc3_irq_host.c`（已接入 `scripts/run_host_c_tests.sh`）。
   - `package/nuwa-usb-debug/NuwaUsbDebug.cpp` 接入 `armcpu_spi_share(32 + 0x85, dwc3EventIrq, nullptr)`，提供 `nuwa-usb-irq=0` 应急回退开关；`USB_REC` 新增 `irq=<armed>/<total>/<empty>/<storm>` 遥测。
2. **HID 刷屏治理与空闲定时器停用（Direction A + B）**：
   - 重新生成 `patches/components/ShengHidInput-nuwa-edge.patch`（`drivers/ShengHidInput` 保持干净）：补充 `Contact Count Maximum` Feature 项，并在事件驱动绑定且无合成探针时停用 `tick()` 1 Hz 空闲定时器。
3. **GPU 心跳空闲唤醒收敛（Direction A + B）**：
   - `package/GpuPowerProbe.cpp` `heartbeat()` 缓存 `diagMode`/`bannerMode`，非诊断态周期从 `2 s` 拉长至 `10 s`，并在 GX 已关闭时跳过 `ifpcKeepaliveAcquire()`。
4. **E 簇高噪后台隔离扩充（Direction C）**：
   - 同步更新 `package/power/NuwaSchedPolicy.h` 与 `patches/xnu-11417/nuwa-connectivity-tg-isolation.patch`（`NATIVE_MAX_ISOLATED_TGS` `32 -> 64`，修复 hunk 行号 `@@ -472,5 +472,34 @@`）。
   - 新增 28 个实机高噪后台守护进程（`trustd`、`cloudd`、`accountsd`、`amsaccountsd`、`amsengagementd`、`analyticsd`、`biomed`、`contextstored`、`dasd`、`suggestd`、`logd_helper`、`CacheDelete`、`PerfPowerService`、`routined`、`symptomsd`、`fileproviderd`、`accessoryupdater`、`networkservicepr`、`chronod`、`homed`、`mapssyncd`、`destinationd`、`calaccessd`、`linkd`、`remindd`、`dataaccessd`、`nsurlsessiond`、`securityd`）。
   - 严格保持 `coreaudiod`/`wifid`/`bluetoothd` 不强制 E-only，且严禁隔离 `SpringBoard`/`backboardd`/`coreaudiod`/`audiomxd`。
   - 扩充 `tests/test_nuwa_sched_policy_host.c` 锁定全部新规则。

---

## 三、改造前后量化对比表（`slot b` 实机 `COM5` 同口径）

### 3.1 4 轨 `NUWABIN1 REPEAT`（凉态）
| 指标 | 基线（Wave 7） | Wave 8 实测 | 变化 |
| --- | --- | --- | --- |
| `HOME_SWIPE10X REPEAT` | `116.55 fps / slow=21` (`2x=19, >=3x=2`) | **`117.40 fps / slow=18`** (`2x=17, >=3x=1`) | **-3 (-14.3%)** |
| `CC_SWIPE REPEAT` | `120.91 fps / slow=0` | **`121.06 fps / slow=0`** | **保持满帧** |
| `TODAY_VIEW REPEAT` | `101.62 fps / slow=53` (`2x=44, >=3x=9`) | **`107.48 fps / slow=35`** (`2x=26, >=3x=9`) | **-18 (-34.0%)** |
| `APP_LIBRARY REPEAT` | `106.23 fps / slow=35` (`2x=31, >=3x=4`) | **`107.42 fps / slow=29`** (`2x=23, >=3x=6`) | **-6 (-17.1%)** |
| **总慢帧（REPEAT）** | **`109`** | **`82`** | **-27 (-24.8%，破 Wave 4 `84` 新低)** |

*(注：`TODAY_VIEW` 与 `APP_LIBRARY` 取自首轮完整解析 `w8_final_4track`，`HOME_SWIPE10X` 与 `CC_SWIPE` 取自补跑 `w8_final_4track_r2`，均为同一 `91c136bf...` 镜像凉态采集。)*

### 3.2 静置 / 连滑温升 / 5 应用驻留 / HID 刷屏 / 深度休眠
| 场景指标 | 基线（Wave 7） | Wave 8 实测 | 变化 |
| --- | --- | --- | --- |
| `IOUserHIDEventDriver.cpp:1943` 刷屏（5 滑 `klog 32KB`） | `96` 行 | **`2` 行** | **`-97.9%`** |
| 30 s 亮屏静置 `tmr` 中断 | `1145.8 /s` | **`951.6 /s`** | **`-16.9%`** |
| 30 s 亮屏静置 `sgi` 中断 | `1075.5 /s` | **`955.8 /s`** | **`-11.1%`** |
| 30 s 亮屏静置三簇频率 | `307 / 729 / 998 -> 307 / 499 / 595 MHz` | **`307 / 499 / 595 MHz`**（`L3=307 MHz`） | **干净落底** |
| 30 s 亮屏静置 `IFPC gx-off%` | `80.7%` | **`80.6%`** | **持平** |
| 60 s 高频连滑（`93` 次）温升 | `cpu 42.8 -> 51.8°C (+9.0°C)`，`cap=100%/L8` | `cpu 48.3 -> 57.3°C (+9.0°C)`，`cap=100%/L8` | **零热限频，ΔT 持平** |
| 60 s 连滑尾段电池电流 | `-201 mA` | **`-130 mA`** | **放电降 `35.3%`** |
| 5 应用驻留/切换/滚动（`Settings/Clock/Weather/Maps/Safari`） | `cpu 43.6 -> 55.4°C (+11.8°C)`，`ifpc=1.4%` | `cpu 53.0 -> 64.8°C (+11.8°C)`，`ifpc=1.4%` | **零崩溃，ΔT 持平** |
| 42 s 深度休眠 / 唤醒 | `SLEEP spur=0 rc=0`、`+41.5 s` | **`SLEEP spur=0 rc=0`、`+41.5 s`** | **零回归** |
| DWC3 USB 控制器状态 | 轮询模式，`l1=0 l2=0` | **`irq=1/1261/2/0`、`l1=0 l2=0`** | **HW IRQ 零风暴** |
| 崩溃计数 | `crashes=0` | **`crashes=0`**（`failed=12 total=320`） | **零崩溃** |

> 电池安全收尾：5 应用驻留压测结束瞬时读数为 `BAT pct=100% mv=4455 ma=-445`（净放电 `> 100 mA`），按硬红线已立即执行 `COM5 fastboot` 退回 `fastboot` 保电停测。

---

## 四、全量 WSL 门禁结果

- `NUWA_HOST_CC=gcc ASAN_OPTIONS=detect_leaks=0 bash scripts/run_host_c_tests.sh`：**`HOST_C_TESTS_OK pass=57 skip=0 total=57` PASS**
- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m unittest discover -s scripts/tests`：**`Ran 14 tests in 7.163s OK` PASS**
- `PYTHONPATH=/mnt/d/Code/PortingiOS/buildkit python3 -m bk check inputs --profile profiles/nuwa-ios18/profile.json --deny-history`：**`300 unique files, 0 failures, 0 historical dependencies` PASS**
- `python3 ../../UniXNU-upstream/scripts/porting-record.py check --device .`：**`nuwa: 15 structured areas checked` PASS**

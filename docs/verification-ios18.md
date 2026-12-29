# nuwa iOS 18.6.2 (`22G100`) 实机验收基线

本文件汇总 `UniXNU-nuwa`（`main` 分支）当前已实机验收通过的基线证据，供 `porting.toml` 稳定引用。历史波次详情保存在 Git 历史中。

## 镜像与构建基线

- 目标机型：Xiaomi 13 Pro (`nuwa` / `SM8550`)，OS 配置：`ios-18.6.2-22G100`（`iPhone14,3` / `D64AP`）
- 当前干净镜像：`.cache/vendor_boot_ios18_w3_bb_p1.img`（`96 MiB`，SHA-256 `b25b9cbce612d8a6cf9e40fb8e2e07b446b29f0ce284a7302453823edcc43fbd`）
- GPU 加速栈：真 `arm64e` `NativeAdrenoMetal`（PR `#138` A740 片上 GMEM 提升默认开启，`CDHash=29b6be6b9e9d404d3682e1b44a6433cca0cbe2f6`，`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765`）
- 验证槽位：仅 `slot b`（`<nuwa-serial>`，严禁触碰 `slot a`）

## 已实机闭环核心指标

| 子系统 | 关键实机证据 | 状态 |
| --- | --- | --- |
| 显示与 120 Hz | `PANEL mode=120 peak=120Hz sw=1 te=16505->8107us dbv=555/328 rc=3 slp=0/2/2/0`（`slp_err=0`），`DISP cpy=0`，`SWP2 ok=4337 rej=0`；`1284×2856` 20:9 满屏与 8 条 UI 几何 `text_fixups` | `device-verified` |
| GPU 显存账本与多任务 | `GPUL=679/0/0/0`（`kIOMemoryLedgerTagGraphics` + `VM_LEDGER_FLAG_FROM_KERNEL` + wired headroom 护栏，0 错误 0 拒绝）；`LLCC en=1 fail=0:0x0:0x0`，`IFPC req=1 st=2 fail=1`，`GPU5 f0`；#38 多任务卡片（`420v`/`420f` ARM64 NEON BT.709）实图完全不透明锐利 | `device-verified` |
| 触控、边缘防误触与键盘 | `HID st=5 dp=1 poll=0 irq=1 cid=3640 ttw=2/0/6`（亮/熄屏 0 Hz GPIO 25 中断 + 双击亮屏）；#35 10 指状态机 + `FTS_TOUCH_PALM` + 竖屏键盘 `10.0 pt` 对称内缩（`0a90641e`） | `device-verified` |
| 音频与音量记忆 | 纯净 DSP-bypass + `NuwaAudioGuard.h`（`-7/-2 dBFS`），`AUDIO st=60 rc=0 mic=1 ioa2=1/2 vol=100 pk=826`，`SPK amps=3 pll=0 err=0`；#2 `MediaExperience` `1d2ea88 → mov w0, #0` 双冷启 0 px 跳变 | `device-verified` |
| 线性马达 | `HAPTICS st=3 id=277/278 rev=404 err=0 flt=0`（`4 ms` 短击、`10 ms` deadline + 刹车、`VMAX=3600 mV` 6 档平滑钳制、`AUTORES_EN=0`） | `device-verified` |
| 存储、4K 内存与稳态治理 | UFS 4.0 零拷贝 16/8 槽 `zc=20907/27379 poison=0/0/0 coh=1/1`，`DATA st=2 gib=210 er=0`；`MEM max=10170MB out=15MB pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0`；#32 `2-strike BG CPUMON`（4 重豁免）、4K 压缩/空闲页水位（8 GiB 封顶）、核心守护进程 Jetsam 保护（`amfid` 与 Band 140+）、`proc_memstat_skip` no-op、corpse fork 抑制 | `device-verified` |
| 原生电池统计与深度睡眠 | `AppleSmartBattery` + `BatteryData` + 4 个 `kern.monotonicclock*` sysctl + `nuwa-perfpower=1`（「设置 → 电池」实图完整显示电池百分比/低电量模式/电池健康与充电/用量区域）；`BAT cyc=47 upd=5/42 pct=100% mv=4460`（0 Hz 门控有效）；125s 熄屏深度睡眠 `SLEEP st=1 phase=1 entries=2 pwr_wakes=2 asleep_ms=173125 spur=0 rc=0 bt_g=1`；`THERM cpu=41.2C gpu=41.6C ddr=40.6C` | `device-verified` |
| 网络与蓝牙 | `WIFI st=17 mhi=21 pwr=1 sta=6 bss=4 err=0`；`BT st=2 drop=0 ibs=10/10` | `device-verified` |
| 视频硬解 | `QcomIris` VPU30 `VPU st=6 state=2 err=0` | `device-verified` |
| 稳定性 | `crashes=0`、`LAST_HANG none`、`IOKIT busy=0 (quiet)`、`ADDN files=39 wr=0 same=39 fail=0 err=0` | `device-verified` |

## 4 轨 `NUWABIN1` 性能基准（24 MHz XNU 时基 `cat=4`）

| 轨迹 | 活跃帧间隔 | `avg` FPS | `p50` | `p95` | `p99` | `>33.3 ms` | 实时 `COM5 fps` |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `home_first` | 459 | `104.32` | `8.27 ms` (`120.9 fps`) | `16.57 ms` | `24.81 ms` | `0` | `cur=109.8 pk=109.8 avg=99.3 low1=81.6` |
| `home_repeat` | 481 | `99.94` | `8.27 ms` (`120.9 fps`) | `16.59 ms` | `33.11 ms` | `0` | `cur=108.0 pk=108.0 avg=101.6 low1=92.4` |
| `settings_first` | 455 | `112.97` | `8.27 ms` (`120.9 fps`) | `8.32 ms` | `24.83 ms` | `3` | `cur=105.6 pk=117.4 avg=98.5 low1=66.7` |
| `settings_repeat` | — | — | — | — | — | — | `cur=112.3 pk=113.3 avg=103.1 low1=79.7` |

（注：`settings_repeat` `trace-dump` 在串口收尾时超时，实时 `COM5 fps` 采样完整记录。）

## 2026-12-28 下一轮推进补充验收（Wave 1 `#41`/`#36` + Wave 2 `#33` + Wave 3 `#35`）

- **`#41` 熄屏 ≥3s 唤醒渐亮**：`NuwaWakeRampPolicy.h` + `NuwaPanelProbe.cpp`（`DISPON` 前显式 `DBV=0`）+ `AppleARMBacklight.cpp`（电源键/TTW 提前异步预唤醒 + 200 ms Q16 二次 ease-out 斜坡 + 2s 兜底重睡）。实机验证 `<3s` 与 `>5s` 熄/亮屏：`PANEL slp=0/2/2/0 dbv=555/328`、`slp_err=0`、`cpy=0`、`SLEEP spur=0 rc=0`。
- **`#33` UFS 4.0 阶段 1 真异步并发**：`NuwaUfsAsyncCore.h` + `ShengUfs-nuwa-async-queue.patch` + `RamBlock-nuwa-async-io.patch`（`hostWrite(0x58)` 后置 `mark_async_active` + `dbrAfter` 补收割、同步 `gOutstanding` 分离、看门狗 CAS 互斥、独立 `ufs-cb` 回调线程解耦、读真异步 / 写 16 槽零拷贝、`kUfsAdaptiveSpinBusySlots=6`）。实机 **`aq=22006/22006/2/0`**、`zc=22020/30837`、`poison=0/0/0`、`coh=1/1`、`DATA er=0`、`COM5` 上线 **`23.5s`**；只读实测硬件寄存器 **`cap=0x3587031f`（`MCQS=0`）、`mcq=0x0`、`ver=0x400`**。
- **`#36` R1+R2 Wi-Fi 定位链**：`NuwaLocationdShim.m` 源码化重编落盘验证 **`[nuwa-loc] pid=66 uid=0 cls=1 hooked=2 loc_en=1 wifi_loc=1 wifi_svc=1`**；`WifiNet.cpp` `kChannelsInfo (207)` + 16 槽带锁游标 + 稀疏缓存防饿死重扫 + `caller_tag` 保留后 **`bss=3→10`、`sc=10/0/t3:0/pc:8/air:2/r11:94/p:44`**；设置定位开关开启、地图状态栏亮起实心白色定位箭头（`➤`），蓝点收敛待后续排查 WPS 响应。
- **`#35` Wave 3 性能与 120s 深度睡眠**：启用 `NativeMetal` PR `#138`（`GPUL=644/0/0/0`）+ `ThermalPolicy.h` 平滑热控/OPP 滑翔器。4 轨 `HOME_SWIPE10X_post_w3` `REPEAT` **`avg=107.91 fps`（较 `99.94` +8.0%）、`p50=8.27 ms`、`p95=16.55 ms`、`p99=16.82 ms`（较 `33.11` 砍半）、`1%low=59.46 fps`、`seg#8=115.2 fps` 且 `>=3x=0.0%`**。120s 熄屏深度睡眠 `SLEEP st=1 phase=1 entries=2 pwr_wakes=2 asleep_ms=182679 spur=0 rc=0`、`THERM 40.8/41.2/41.0°C`、`BAT 100% / 4462 mV / ma=0`、`crashes=0`、`LAST_HANG none`。

## 主机 C 单测门禁（ASan+UBSan+`-Wall -Wextra -Werror`，18/18 `PASS`）

- `test_battery_wake_policy_host.c`
- `test_nuwa_audio_guard_host.c`（链接 `package/NuwaCs35l41.c -lm`）
- `test_nuwa_audio_shutdown_host.c`
- `test_nuwa_bt_sleep_policy_host.c`
- `test_nuwa_button_core_host.c`
- `test_nuwa_charge_policy_host.c`（链接 `package/ShengBattmgr.c`）
- `test_nuwa_cpumon_policy_host.c`
- `test_nuwa_ftm5_irq_host.c`
- `test_nuwa_gpu_ledger_host.c`
- `test_nuwa_haptics_host.c`
- `test_nuwa_rest_policy_host.c`
- `test_nuwa_touch_edge_host.c`
- `test_nuwa_wake_ramp_host.c`
- `test_nuwa_wifi_scan_cursor_host.c`
- `test_nuwa_ufs_async_host.c`（`-Ipackage/nuwa-ufs -pthread`）
- `test_nuwa_perf_thermal_policy_host.c`
- `test_nuwa_sched_policy_host.c`
- `test_nuwa_baseband_phase1_host.c`（链接 `NuwaBasebandGate.c` / `NuwaModemQrtr.c` / `NuwaModemRmtfs.c` / `NuwaModemTftp.c`）

## 2026-12-28 调度 / 定位蓝点 / 基带 Phase 1 补充验收

- **`#42` 负载与多场景调度优化（已闭环）**：合批合入 XNU 11417 `nuwa-x3-dual-gate-sched.patch`、`nuwa-vm-preheat-64k.patch`、`nuwa-connectivity-tg-isolation.patch`（零头文件改动，`ml_get_cluster_count()` 护栏，`coreaudiod` 豁免绑 E 核），叠加 `package/power/NuwaSchedPolicy.h` 与 `CpuFreqProbe.cpp`/`GpuPowerProbe.cpp` perfcontrol v7 WI/quantum 瞬时 Boost（300 ms 触摸 / 200 ms 滞回 / 静止低帧不误抬频）。实测 `HOME_SWIPE10X_post_w12` `REPEAT` **`avg=108.69 fps`（+8.8% vs `99.94`）、`p50=8.27 ms`、`p95=16.58 ms`、`p99=16.63 ms`、`1%low=60.11 fps`、`1x=90.0%`、`seg#4/6/8/10=112.5–113.9 fps`（`>=3x=0.0%`）**；120s+ 深度睡眠 **`SLEEP asleep_ms=155308 spur=0 rc=0`、`THERM cpu=38.1C gpu=38.5C ddr=38.2C`、`PSCI pd_cpu=0/1726/1843/18812/16853/7511/7551/231`**。
- **`#36` Wi-Fi 定位蓝点（已闭环）**：`WifiScanPolicy.h`（20s 周期有界 WPS 重扫）、`NuwaWifiScanCursor.h`（`(pid, req_key)` 16 槽 LRU 游标）、`WifiNet.cpp`（26 信道有界扫描、IE 1/50 `rates[]`、不覆盖活跃 `gHwScanActive`、`ioctl 470/471/473/481/483`）。实机地图**已收敛真实蓝点并加载实时天气角标**（`bss=11`、`air:4`、`r11:72`、`rx=13677`，不含任何位置隐私信息）。
- **`#22` SDX70 5G 基带 Phase 1（代码与主机单测就绪，默认 `baseband=0`）**：合入 `package/baseband/`（只读传输层 + RAM-only RMTFS + 只读 TFTP + QMI DMS/UIM/NAS 解析 + IMEI/ICCID/IMSI 强脱敏）。实机 `baseband=0` 默认验证 `BB off`、`crashes=0`、`LAST_HANG none`、`ADSP/AUDIO/WIFI/BT/UFS` 零回归；临时开启 `baseband=1` 引导后约 ~35s 在 `MP_ASSIGN` SMC 调用处触发 TZ 复位回退 `fastboot`，已安全恢复 `board.toml` 与 `vendor_boot_ios18_w3_bb_p1.img`。

## 2026-12-28 Wave 1/2/3（`#45`/`#44`/`#43`/`#35`/`#33`/`#9`）补充验收

- **当前最新镜像**：`.cache/vendor_boot_ios18_w123_all.img`（`96 MiB`，SHA-256 `dc6e7b6c5e92d8a92081c3d3fc5922cf29815ecb9c7fef0177c690d9e920bbe9`），`NativeAdrenoMetal`（`arm64e`，`CDHash=486b121a23f25a751a79b175cefc8886016a2cfa`），`libNuwaAppleID.dylib`（`CDHash=41a27c6b64728887f54806598342d3dfd2614d74`）。
- **`#45` 地图小组件花屏（已闭环）**：根因为上游 `cpp/pm4-a740/src/ib_writer.cpp` 7 处 `CCU_CLEAN→CCU_INVALIDATE` `WMW+WFI` 分割仅判断 `is_a750()` 遗漏 A740。合入 `patches/native-metal/0006-nuwa-a740-ib-writer-wmw-wfi-parity.patch`（`6e484f5` 基线 + PR `#138` `!post_any_load` + `0004` BC `TILE6_3`），连续 2 次启动实图验证负一屏地图小组件 100% 清晰无 `16×4` 黑块，且 `#38` App Switcher 多任务卡片完全不透明零回归。（注：上游 `NativeMetal@19d7e705` PR `#144`/`#145` 在 `22G100` 触发 `backboardd`/`cameracaptured` `SIGBUS` `libFosl_dynamic.dylib`，未合入。）
- **`#44` 设置冷启动延迟（已闭环）**：`userland/NuwaAppleID.mm` 新增 `dladdr` 白名单过滤（跳过非目标 dylib），`WifiNet.cpp` 已连接缓存扫描延迟 `2000→350ms` 且防 `wps_rescan_due` 劫持 `kScanTypeCached`。实图验证冷启动 `+1.0s` 全部图标、Wi-Fi 与蓝牙状态均已就绪（不含真实 SSID/位置信息）。
- **`#35` / `#43` 内核瘦身与 4 轨性能**：`nuwa-perf-strip-dev-overhead.patch`（`__ubsan_handle_` `6,661 → 0`）、`nuwa-arm64-tlbirange.patch`（`tlbi rva*` `0 → 5`）、实证 LSE `2,595` 处；`TOUCH_BOOST_MS=500`、`COOLDOWN_FLOOR_PCT=65`、`gpu-dcvs-boost-ms=500`。实测 `HOME_SWIPE10X_post_w123` `REPEAT` **`avg=113.11 fps`、`p99=16.59 ms`、`1%low=60.29 fps`、`1x=94.6%`（`seg#4/6/8/10=118.2 fps`），`THERM 50.1→56.9°C`（较基线 `74.6°C` 低 `18°C`）、`IFPC fail=+0`**；`APP_LIBRARY_post_w123` `ALL avg=88.41 fps`、`1%low=40.22 fps`。
- **`#33` UFS 4.0 遥测与中断聚合**：`NuwaUfsTelemetryCore.h` + `ShengUfs-nuwa-telemetry-iacr.patch` 上线 `UTRIACR (0x4C)=0x81010401` 与 `IOBlockStorageDriver` 大包读属性；实机 **`UFS2 wb=st:2/en:1/fl:0x7->0x7/life:6/av:10/cur:6144 iacr=0x81010401`**、`aq=23433/23433/0/0`、`poison=0/0/0`、`coh=1/1`、`DATA er=0`。（`link=pm:0x0` `DME_GET` 时序与 `ufs-bench` 实装待后续跟进。）
- **`#9` 两阶段开机计时与 `.addon-digest`**：`nuwa-addon-digest-fastpath.patch` + `NuwaBootTimingCore.h` + `timeout = 1` + GPU `IOSleep(10)` 细粒度等待。Boot 2 热启命中 **`ADDN files=39 wr=0 same=39 fail=0 err=0`**、`COM5` 上线 **`21.4s`**；`boot-time` 实测 **`stage1_bar=45.0s`**（`exec:launchd=20.5s` → `exec:SpringBoard=41.9s` [`dt=21.4s`]）、**`stage2_logo=22.9s`**，50+ 系统 App 完整保留。
- **Boot 2 120s 深度睡眠回归**：`SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=135814 spur=0 rc=0 bt_g=1 bt_r=0`，`PANEL mode=120 peak=120Hz sw=1 dbv=291/328 rc=3 slp=0/1/1/0`，`GPUL=982/0/0/0`，`BAT pct=100% mv=4467 ma=0`，`THERM 45.9/44.7/45.0°C`，`crashes=0`，`LAST_HANG none`。
- **新增主机 C ASan+UBSan 单测（6/6 `PASS`）**：`test_nuwa_perf_thermal_policy_host`、`test_nuwa_ufs_async_host`、`test_nuwa_sched_policy_host`、`test_nuwa_ufs_telemetry_host`、`test_nuwa_tlbirange_param_host`、`test_nuwa_boot_timing_host`。

## 2026-12-29 Wave 1–3 攻坚与 `#46` 网络日志静默验收

- **当前最新镜像**：`.cache/vendor_boot_ios18_w123_p2a.img`（`96 MiB`，SHA-256 `e5519989efe4b3e1a74e59ef79f11bcf8f60bca68c24194cc39e3e47aa98f6f8`），`NativeAdrenoMetal`（`arm64e`，`CDHash=28440e8c16da533dd0ad2de05dbddb9781650c88`，含完整 7 站点 `0006` A740 `WMW+WFI` + `0007` `ca-free-wakeup -0.00008s`）。
- **`#33` UFS 4.0 `DME_GET` + 只读 `ufs-bench`（已闭环）**：修复 `ShengUfs-nuwa-telemetry-iacr.patch` 中 `native_ufs_dme_get() != 0` 语义反转、`NuwaUfsTelemetryCore.h` 补齐 `FASTAUTO`/`SLOWAUTO`、实装 100% 只读 `native_ufs_bench_run()`（`gBenchBusy` 防重入、64 MiB 只读 OS 镜像锚定、`QD <= 16`）。实机 **`UFS2 link=pm:0x11/tx:HG5x2/rx:HG5x2/hs:A wb=st:2/en:1/fl:0x7->0x7/life:6/av:10/cur:6144 iacr=0x81010401`**（确认 HS-Gear5×2）；**`UFS_BENCH rc=0 st=0 seq1=1948MB/s seq16=1764MB/s r4k1=13048IOPS(avg=76us,p99=86us) r4k16=11857IOPS(avg=84us) err=0`**。
- **`#46` XNU 11417 网络日志风暴静默 & `ThermalProbe.h` TSENS 范围防护（已合入并通过 3× klog 全 0 验证）**：新增 `profiles/nuwa-ios18/net_log_objects.py` 叶对象替换接入 `stage_kernel_link.py`（`TLEF_LOG`/`ULEF_CONNECT` 精确锚点替换、保留 sysctl 变量定义、零 `-Wno-*`），Darwin `nm` 实证 `_tcp_log_enable_flags`/`_udp_log_enable_flags` 存在；`scripts/tests/test_nuwa_net_log_objects.py` 5/5 OK；`package/ThermalProbe.h` 补齐 `-40°C..150°C` 范围检查；3 次实机 `klog` 均确认 **`tcp connect=0`、`tcp_connection_summary=0`、`udp connect=0`**。
- **`#43` 桌面去毛刺与 App 资源库（未达硬指标，已如实留存 `ISSUES.md`）**：
  - `p1b`（去掉 `-0.0005s`）退化：`HOME_SWIPE10X REPEAT 110.65 fps (1x=91.9%)`、`APP_LIBRARY ALL 67.14 fps (p50=16.53 ms)`（实证面板 TE `8.241 ms < 8.264 ms`）；精简 `0006` 为 3 站点复现 `#45` 地图小组件花屏（已恢复完整 7 站点）。
  - `p2a`（`ca-free-wakeup -0.00008s` + 完整 7 站点 `0006`）：干净稳态（`47–52°C`, `cap=100%`）`HOME_SWIPE10X REPEAT avg=112.84 fps, 1x=93.7%, p99=16.59 ms, 1%low=60.29 fps`（`seg#4/6/8/10=116.7/118.1/118.1/117.3 fps`，`seg#6/8 97.6% 1x`，原 `9–12` 帧周期峰消退）；`APP_LIBRARY ALL avg=68.25 fps, p50=8.35 ms, 1x=50.2%`。
  - `p2b`（单项测试 `supportsMemorylessRenderTargets=YES`）大幅退化：`HOME_SWIPE10X REPEAT 62.98 fps`、`APP_LIBRARY 66.67 fps`（已立即回退为 `NO` 并回刷 `p2a`）。
- **`#9` 26 条无漏点开机剖面（待实质压缩，已如实留存 `ISSUES.md`）**：`BootProgress.c` 无锁打点前置 + `NuwaBootTimingCore.h` 锚定 `handoff_idx`/`first_swap` + `nuwa-bindfs-volattr-lsd.patch`。Boot 1/Boot 2 `stage1_bar=44.0s`、`exec:launchd=20.5/20.8s → SpringBoard/首批守护进程=41.6/41.8s (dt=21.0–21.2s)`、Boot 2 `ADDN files=39 wr=0 same=39 fail=0`、`COM5` 上线 `21.4s`。
- **Boot 2 & 120s 深度睡眠回归**：`SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=113979 spur=0 rc=0`、`GPUL=692/0/0/0`、`crashes=0`、`LAST_HANG none`、`THERM 58.1/52.2/51.7°C`、`BAT pct=100% mv=4488 ma=+932 mA`。
- **全量门禁**：`tests/` 21/21 主机 C 单测（`-Wall -Wextra -Werror` + ASan/UBSan）PASS，`test_nuwa_net_log_objects.py` 5/5 OK，`porting-record.py check` RC=0（14 structured areas checked）。

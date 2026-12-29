# nuwa iOS 18.6.2 (`22G100`) 实机验收基线

本文件汇总 `UniXNU-nuwa`（`main` 分支）当前已实机验收通过的基线证据，供 `porting.toml` 稳定引用。历史波次详情保存在 Git 历史中。

## 镜像与构建基线

- 目标机型：Xiaomi 13 Pro (`nuwa` / `SM8550`)，OS：`ios-18.6.2-22G100`（`iPhone14,3` / `D64AP`），槽位：仅 `slot b`（`<nuwa-serial>`）
- 当前干净镜像：`.cache/vendor_boot_ios18_w3f_bb.img`（`96 MiB`，SHA-256 `12b545074aadd735ebcee14316fd7a2af26bfeb731ff633ef5b6acd64bb411b2`）
- GPU 加速栈：真 `arm64e` `NativeAdrenoMetal`（`6e484f5` + PR `#138` + 完整 7 站点 `0006` A740 `WMW+WFI`，`CDHash=486b121a23f25a751a79b175cefc8886016a2cfa`，`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765`）

## 核心子系统基线

| 子系统 | 关键实机证据 | 状态 |
| --- | --- | --- |
| 显示与 120 Hz | `PANEL mode=120 peak=120Hz sw=1 te=16505->8107us dbv=281/328 rc=3 slp=0/6/6/0`（`slp_err=0`），`DISP cpy=0`，`SWP2 rej=0`；`1284×2856` 20:9 满屏与 `#41` 200 ms Q16 唤醒渐亮 | `device-verified` |
| GPU 与多任务 | `GPUL=645/0/0/0`，`LLCC en=1 fail=0`，`IFPC req=1 st=2`；`#45` 地图小组件完整 7 站点 `0006` 无黑块；`#38` 多任务卡片 NEON BT.709 锐利不透明 | `device-verified` |
| 存储与开机（`#33`/`#9`） | `UFS2 link=pm:0x11/tx:HG5x2/rx:HG5x2/hs:A iacr=0x81010401`、`native-ufs-ah8=0`（回退避免写 IOPS 退化）；`w23_final` `seq1=2016→seq16=3618MB/s`、`r4k1=12943→r4k16=165287IOPS(avg=6us)`、`sync_seq=804→async_seq=895MB/s`、`async_w4k16=197150IOPS verr=0`（历史 `r2b` `async_seq=1736MB/s` / `async_w4k16=295910IOPS`）；`final_clean` `aq=46779/46779 aq_e=0x0 poison=0/0/0`、`DATA st=2 er=0`；`launchd→SpringBoard dt=6.4s`、`stage1_bar=29.2s`、`ADDN files=39 wr=0 same=39 fail=0` | `device-verified` |
| 内存与日志（`#32`/`#46`） | `MEM max=10170MB pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0`；`NETLOG_SYSCTL PASS tcp/udp=0->1->1->0->0`、`klog tcp/udp=0`；`__ubsan_handle_` `0`、`tlbi rva*` `5`、LSE `2,595` | `device-verified` |
| 触控/音频/马达 | `HID st=5 dp=1 poll=0 irq=1 cid=3640 ttw=2/0/6`（10 指+防误触+`10.0 pt` 键盘内缩）；DSP-bypass + `NuwaAudioGuard.h` `AUDIO st=60 rc=0 SPK amps=3 err=0`（`#1` 待实耳复核、`#2` 已闭环）；`HAPTICS st=3 err=0 flt=0` | `device-verified` |
| 网络/蓝牙/视频 | `WIFI st=17 err=0`（`#36` 蓝点已闭环、`#15` 登录未闭环）、`BT st=2 drop=0`、`VPU st=6 state=2 err=0` | `device-verified` |
| 传感器与接近（`#11`/`#30`） | **双闭环**：`sensors=2` 默认开启，`SENS st=5 err=0 q190=1 fnd=0xf str=0xf als=8 ori=1/1 prox=0/0/2/3 chip=sscpack1`；熄屏 `NuwaSensorSleepPolicy.h` 停流 + `armcpu_spi_park_to_boot(1)`；`SHID acc=3/1755/0/1/0 gyr=3/1755/0/1/0 ori=3/1/0/1/0 als=4/5/0/1/0 prox=4/10/0/1/0`（零错误） | `device-verified` |
| 摄像头（`#16`） | **满幅 `360×480` + 步长修复 + 零崩溃拍照已闭环**：`CTM=1` + `2611414`/`2611ac0` 绕过、`H16ISP.mediacapture`（`CDHash=b221d971…533b`）按 `ctrl[3]` 原子同步 `(srcW, srcH, srcStride, bayer)`；`CAM live s=1 done=45 avg=49 max=125`、`DISP fps=88.9/pk=104.4`、`IMG_0008.HEIC` `786,401 B`、`crashes=0`（亮场 `done=150 avg=82 max=235` 色彩自然清晰无黑边无彩条）；`IMX989` 待续 | `device-verified` |
| 基带与逃生护栏（`#22`/`#21`） | **Wave 3 突破 `TCSR_MUTEX_3=0x01f43000` + `GLINK IPCRTR` + `QRTR srv=2[42,2b]` + `ADSP` 先行等待**：`baseband=1` + `bb-glink=1` 与 `ADSP st=13`/`BAT 100%`/`AUDIO st=60`/`sensors=2` 稳定共存（`BB st=4 step=8 err=0 smp=2 glk=1 srv=2[42,2b,0,0] pn=7907 tx=8/0 rx=3 h=1/1 ok`、`w3d_bb` 125s 深度睡眠 `asleep_ms=107791 spur=0 rc=0`、`crashes=0`、`LAST_HANG none`）；Wave 4 Gate 0 双端逃生已实装并校验 `cleared == present`（`PASSCODE_CLEAR ok present=0 cleared=0`） | `partial` |
| 深度睡眠与热稳态 | `w4` 125s 深度睡眠：`SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=105044 spur=0 rc=0`、`PSCI pd=47474 err=0`、`THERM 53.8/52.6/50.9°C`、`BAT 100%/4461mV/ma=0`、`AUDIO st=60 tx=3325 rx=3325`、`SPK amps=3 err=0`、`LAST_HANG none`（启动瞬间 `crashes=1` `kbd sig11`，睡眠零新增） | `device-verified` |

## 4 轨 `NUWABIN1` 帧率基准（如实记录 `#43` 差距）

| 版本与条件 | `HOME_SWIPE10X REPEAT` | `APP_LIBRARY REPEAT` | `TODAY_VIEW REPEAT` | 备注 |
| --- | --- | --- | --- | --- |
| `r2b` 凉机基线 (`3daf4843`) | `117.06 fps` / `1x=97.3%` / `p99=16.52 ms` / `1%low=60.53 fps` | `90.00 fps` / `1x=71.5%` | `86.62 fps` / `1x=66.2%` | `seg#6/8 121.1 fps (100% 1x)` |
| `final_clean` 实测 (`7a78977f`) | `109.44 fps` / `1x=90.3%`（`seg#3/7 115.3 fps`） | `79.98 fps` | `84.98 fps` | 偏热 `55.3→58.1°C`；`#43` 未达 `1x>=99%` / `p99<=9ms` / `1%low>=100`，继续保留 `ISSUES.md` |

## Wave 2 `#48` 功耗剖面同口径对比（`NuwaPowerOptPolicy.h`）

| 场景 | 优化前 `w2_pre2` (`7ec9bef9`) | 优化后 `w23` (`58ad8d31`) | 备注 |
| --- | --- | --- | --- |
| `screen_off_idle` (120s) | `ifpc_off=96.0%`, `mem_T0=100%`, `psci_pd=42399`, `BAT 4469mV/0mA`, `45.9→40.4°C` | `ifpc_off=100.0%`, `mem_T0=100%`, `psci_pd=42328`, `BAT 4463mV/0mA`, `45.9→39.6°C` | 已复核零回归 |
| `app_switch` (40s 亮屏) | `mem_T2=95.0%`, `ifpc_off=2.5%`, `psci_pd=0`, `BAT 4448mV/-250mA/-1112mW` | `mem_T2=72.8% (-22.2%)`, `ifpc_off=12.5% (5.0×)`, `psci_pd=1409`, `BAT 4458mV/0mA` | 拖尾显著收敛 |
| `screen_on_idle` (60s) | `DBV=600`, `ifpc_off=0.0%`, `panel_div=[100%,0,0,0]`, `mem_T2=47.3%`, `BAT +343mA` | 自动锁屏（`panel_dbv=0`）：`ifpc_off=98.6%`, `mem_T0=94.8%`, `psci_pd=31099` | 亮屏常亮态待补采 |
| `swipe_120hz` (30s) | `mem_T2=97.8%`, `gpu_opp[8]=97.6%`, `ifpc_off=0.0%`, `BAT -162mA/-724mW` | 已合并进 `final_clean` `HOME_SWIPE10X`（`IFPC_DELTA_SWIPE off=+0`） | 见上表帧率差距 |
| `video_1080p60` (60s) | 未采集（需 Safari 打开局域网 `.cache/vpu-test/p60.html`） | 未采集 | 保留 `ISSUES.md #48` |

## Wave 3 `#47` 感知亮度曲线（`NuwaBacklightCurve.h`，默认 mode `2` γ=2.2，待人工肉眼复核）

| 控制中心滑块 | `10% (y=1615)` | `25% (y=1535)` | `50% (y=1402)` | `75% (y=1269)` | `100% (y=1136)` |
| --- | --- | --- | --- | --- | --- |
| 目标 / 实发 DBV | `213 / 21` | `338 / 45` (`+24`) | `553 / 120` (`+75`) | `777 / 247` (`+127`) | `1009 / 435` (`+188`) |

- `y=1136` 仅覆盖滑块中段（满量程 `2047`）；`<3s` 唤醒 `slp=0/5/5/0 dbv=32/328 slp_err=0 cpy=0`、`>5s` 唤醒 `slp=0/6/6/0 dbv=32/328 slp_err=0 cpy=0`。

## 主机 C 单测门禁（ASan+UBSan+`-Wall -Wextra -Werror`，`32/32` PASS + Python `5/5` OK + `porting-record` `14/14`）

- `tests/`（30 项）：`test_battery_wake_policy_host`、`test_nuwa_audio_guard_host`、`test_nuwa_audio_shutdown_host`、`test_nuwa_bt_sleep_policy_host`、`test_nuwa_button_core_host`、`test_nuwa_charge_policy_host`、`test_nuwa_cpumon_policy_host`、`test_nuwa_ftm5_irq_host`、`test_nuwa_gpu_ledger_host`、`test_nuwa_haptics_host`、`test_nuwa_rest_policy_host`、`test_nuwa_touch_edge_host`、`test_nuwa_wake_ramp_host`、`test_nuwa_backlight_curve_host`、`test_nuwa_power_opt_host`、`test_nuwa_wifi_scan_cursor_host`、`test_nuwa_ufs_async_host`、`test_nuwa_perf_thermal_policy_host`、`test_nuwa_sched_policy_host`、`test_nuwa_baseband_phase1_host`、`test_nuwa_boot_timing_host`、`test_nuwa_thermal_probe_host`、`test_nuwa_ufs_telemetry_host`、`test_nuwa_tlbirange_param_host`、`test_nuwa_pid1_trace_host`、`test_nuwa_net_log_sysctl_host`、`test_nuwa_sensors_wave1_host`、`test_nuwa_camera_wave2_host`、`test_nuwa_baseband_phase2_host`、`test_nuwa_passcode_escape_host`
- `package/tests/`（2 项）：`test_nuwa_panel_ltpo_host`、`test_nuwa_ufs_window_host`
- Python：`scripts/tests/test_nuwa_net_log_objects.py`（5/5 OK）

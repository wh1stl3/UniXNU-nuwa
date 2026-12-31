# nuwa iOS 18.6.2 (`22G100`) 实机验收基线

本文件汇总 `UniXNU-nuwa`（`main` 分支）当前已实机验收通过的基线证据，供 `porting.toml` 稳定引用。历史波次详情保存在 Git 历史中。

## 镜像与构建基线

- 目标机型：Xiaomi 13 Pro (`nuwa` / `SM8550`)，OS：`ios-18.6.2-22G100`（`iPhone14,3` / `D64AP`），槽位：仅 `slot b`（`<nuwa-serial>`）
- 当前干净镜像：`.cache/vendor_boot_ios18_ifpc_appleid_nacd.img`（`100,663,296 B`，SHA-256 `3449d470f86ab4b9d4951ebac59a1f091bff40de49c8b1fcb27ea7bf28e613f8`）
- GPU 加速栈：真 `arm64e` `NativeAdrenoMetal`（`6e484f5` + PR `#138` + 完整 7 站点 `0006` A740 `WMW+WFI`，`CDHash=486b121a23f25a751a79b175cefc8886016a2cfa`，`OVERLAY_OK entries=40 mach_o_cdhashes=13`）

## 核心子系统基线

| 子系统 | 关键实机证据 | 状态 |
| --- | --- | --- |
| 显示与 120 Hz | `PANEL mode=120 peak=120Hz sw=1 te=16505->8107us dbv=281/328 rc=3 slp=0/6/6/0`（`slp_err=0`），`DISP cpy=0`，`SWP2 rej=0`；`1284×2856` 20:9 满屏与 `#41` 200 ms Q16 唤醒渐亮 | `device-verified` |
| GPU 与多任务 | `GPUL=645/0/0/0`，`LLCC en=1 fail=0`，`IFPC req=1 st=2`；`#45` 地图小组件完整 7 站点 `0006` 无黑块；`#38` 多任务卡片 NEON BT.709 锐利不透明 | `device-verified` |
| 存储与开机（`#33`/`#9`/`#49`） | **Wave 1 `#49` 四大竞态已闭环**：`nuwa_rb_range_table` 读写范围锁、eligible-before-DBR CAS、`ocs==0x0f` 与 `UTRLCLR` 隔离态、三态 `forceImmIrq`、`ForeignSeed` 保护；实机 `UFS aq=15423/15423 aq_e=0x0 poison=0/0/0`、`DATA st=2 er=0`、`ADDN files=39 wr=0 same=39 fail=0` | `device-verified` |
| 内存与日志（`#32`/`#46`） | `MEM max=10170MB pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0`；`NETLOG_SYSCTL PASS tcp/udp=0->1->1->0->0`、`klog tcp/udp=0`；`__ubsan_handle_` `0`、`tlbi rva*` `5`、LSE `2,595` | `device-verified` |
| 触控/音频/马达 | `HID st=5 dp=1 poll=0 irq=1 cid=3640 ttw=2/0/6`（10 指+防误触+`10.0 pt` 键盘内缩）；DSP-bypass + `NuwaAudioGuard.h` `AUDIO st=60 rc=0 SPK amps=3 err=0`（`#1` 待实耳复核、`#2` 已闭环）；`HAPTICS st=3 err=0 flt=0` | `device-verified` |
| 网络/蓝牙/视频/Apple ID | `WIFI st=17 err=0`（`#36` 蓝点已闭环）、`BT st=2 drop=0`、`VPU st=6 state=2 err=0`；**`#15` Apple ID 登录/退登/重登/App Store 自动登录已打通（v9 `16 KiB` `inject_store26.m`）**：`ADDN files=40 wr=1 same=39 fail=0 err=0`、`BootWatchdogPolicy.c` 禁用 `com.apple.adid`、剥离 GSA `X-Apple-I-SRL-NO` 消除 `HTTP 433 ec=-29004`、`nac_relay http=200 in=694 out=1221`、`signin/v2/login http=200 status=0 nac=1`、`getPhoto http=200 (107,577 B)`、`apsd identity=LOADED`（剩余：iCloud 存储行卡顿、App Store 云图标/获取回弹、`redwood_nacd` 16K `SIGBUS`；详见 [2026-12-31-16k-appleid-login-observation.md](2026-12-31-16k-appleid-login-observation.md)） | `partial` |
| 传感器与接近（`#11`/`#30`） | **双闭环**：`sensors=2` 默认开启，`SENS st=5 err=0 q190=1 fnd=0xf str=0xf als=8 ori=1/1 prox=0/0/2/3 chip=sscpack1`；熄屏 `NuwaSensorSleepPolicy.h` 停流 + `armcpu_spi_park_to_boot(1)`；`SHID acc=3/1755/0/1/0 gyr=3/1755/0/1/0 ori=3/1/0/1/0 als=4/5/0/1/0 prox=4/10/0/1/0`（零错误） | `device-verified` |
| 摄像头（`#16`） | **Wave 1 新版 `H16ISP.mediacapture` 已重打包入 `gpuaddon.bin`**：`CDHash=1aeeacb89463219dd48fc1fa1eec4ea3dd2e8c00`、`ADDN files=39 wr=0 same=39 fail=0 err=0`；**3× 切换实测**：前摄 `OV32C` 稳态满幅 `360×480` 清晰（`w3_cam_f2`/`w3_cam_shutter`），`crashes=0`，`LAST_HANG none`；但初开后摄 `S5KJN1`（`w3_cam_r1`）出现错位条纹，切换瞬态出现深绿未初始化帧（待修） | `partial` |
| 基带与逃生护栏（`#22`/`#21`） | **Wave 1 TFTP 修复实证**：已切独立 `IOLock` 只读 `FatVolume` + 有界纯 RAM `/readwrite/` overlay（`8×1 MiB`，零 UFS 写）+ `QMI_LOC` 4 项修复（`AFW` TLV `0x10`/`0x11`、`START` TLV tag、`INJECT_UTC_TIME`、内核安全 IEEE-754 位存储）；实测 `BB st=4 step=8 err=0 smp=6 glk=1 srv=47[42,2b,f,ffe4] seen=7 m=5 om=134/3 ne=14a tx=527/1 rx=118 sr=4/7/26 tr=10/3/3 rw=6/0 d=7 u=3 n=0/3 l=0/0/0 miss=mcfg.tmp`（`tr` 从 `7/0/7` 跃升至 `10/3/3 rw=6/0`，`om=134/3` 仍待查）；**Wave 2.1 `#21`** `ACM st=1 opens=5 calls=19 last=0 kb=1/2 pw=0`（`NativeKeyStoreKeybagFile.h` 首次 `ENOENT` 初始化已打通，`passcode-clear` 同步重置 RAM+磁盘；设置 UI 确认 `123456` 触发重启回 fastboot，疑似只读上游 `NativeKeyStoreCrypto.h` Argon2id 约 6 KiB 栈数组溢出 16 KiB 内核栈） | `partial` |
| 深度睡眠与热稳态 | `w4` 125s 深度睡眠：`SLEEP st=1 phase=1 entries=1 pwr_wakes=1 wifi_m3=0 usb_inh=1 asleep_ms=105044 spur=0 rc=0`、`PSCI pd=47474 err=0`、`THERM 53.8/52.6/50.9°C`、`BAT 100%/4461mV/ma=0`、`AUDIO st=60 tx=3325 rx=3325`、`SPK amps=3 err=0`、`LAST_HANG none`（启动瞬间 `crashes=1` `kbd sig11`，睡眠零新增） | `device-verified` |

## 4 轨 `NUWABIN1` 帧率基准（如实记录 `#43` 差距）

| 版本与条件 | `HOME_SWIPE10X REPEAT` | `APP_LIBRARY REPEAT` | `TODAY_VIEW REPEAT` | 备注 |
| --- | --- | --- | --- | --- |
| `r2b` 凉机基线 (`3daf4843`) | `117.06 fps` / `1x=97.3%` / `p99=16.52 ms` / `1%low=60.53 fps` | `90.00 fps` / `1x=71.5%` | `86.62 fps` / `1x=66.2%` | `seg#6/8 121.1 fps (100% 1x)` |
| `final_clean` 实测 (`7a78977f`) | `109.44 fps` / `1x=90.3%`（`seg#3/7 115.3 fps`） | `79.98 fps` | `84.98 fps` | 偏热 `55.3→58.1°C` |
| **Wave 2 凉机实测 (`w1_camhal` `11d82d51`)** | **`115.86 fps`** / `1x=96.2%` / `p99=16.57ms` / `1%low=60.34fps`（`-1.02%` vs `r2b`） | **`90.41 fps`** / `1x=68.2%`（`+0.46%`） | **`96.41 fps`** / `1x=80.7%`（`+11.30%`） | `45.1–45.5°C` 起测；**全部通过 `<= 1–2%` 硬门禁**（`seg#3=121.0 / seg#9=121.1 100% 1x`） |

## Wave 2 `#48` 功耗剖面同口径对比（`NuwaPowerOptPolicy.h`）

| 场景 | 优化前 `w2_pre2` (`7ec9bef9`) | 优化后 `w23` (`58ad8d31`) | 备注 |
| --- | --- | --- | --- |
| `screen_off_idle` (120s) | `ifpc_off=96.0%`, `mem_T0=100%`, `psci_pd=42399`, `BAT 4469mV/0mA`, `45.9→40.4°C` | **`ifpc_off=100.0%`, `mem_T0=100.0%`, `psci_pd=42178`, `BAT 4456mV/0mA`, `45.5→42.8°C`** | `w1_camhal` 实测零回归 |
| `app_switch` (40s) | `mem_T2=95.0%`, `ifpc_off=2.5%`, `psci_pd=0`, `BAT 4448mV/-250mA/-1112mW` | **`ifpc_off=9.3%`, `BAT 4450mV/-192mA/-854mW` (`-23.2%`), `49.5→66.4°C`** | 显著降耗 |
| `screen_on_idle` (60s, 常亮 `DBV=600`) | `DBV=600`, `ifpc_off=0.0%`, `panel_div=[100%,0,0,0]`, `mem_T2=47.3%`, `BAT +343mA` | **`DBV=600`, `panel_div=[39.1%,36.0%,24.9%,0.0%]` (60.9% 60/30Hz), `ifpc_off=96.5%`, `mem_T2=14.5%`, `BAT 4461mV/0mA`, `45.5→45.5°C`** | 真亮屏 LTPO+IFPC 实证打通 |
| `swipe_120hz` (30s) | `mem_T2=97.8%`, `gpu_opp[8]=97.6%`, `ifpc_off=0.0%`, `BAT -162mA/-724mW` | **`BAT 4452mV/-128mA/-569mW` (`-21.4%`), `gpu_busy=31.6%`, `ifpc_off=0.3%`, `45.9→54.6°C`** | 同步通过凉机 4 轨门禁 |
| `video_1080p60` (60s) | 未采集 | **`VPU st=6 state=2 err=0 irq=5681` 硬解 `2,934/2,858` 帧（瞬态 `-895mA`/`84.8°C`）；60.33s 剖面 `cpu_busy=[98.6,13.7,4.4]%`、`mem_T2=83.6%`、`l3_T1=87.4%`、`ifpc_off=100.0%`、`panel_div=[3.9%,5.0%,91.1%,0.0%]`、`BAT 4454mV/-308mA→4462mV/0mA`、`57.7→51.0°C`** | 5/5 场景表补齐，**正式关闭 `#48`** |

## Wave 3 `#47` 感知亮度曲线（`NuwaBacklightCurve.h`，默认 mode `2` γ=2.2，待人工肉眼复核）

| 控制中心滑块 | `10% (y=1615)` | `25% (y=1535)` | `50% (y=1402)` | `75% (y=1269)` | `100% (y=1136)` |
| --- | --- | --- | --- | --- | --- |
| 目标 / 实发 DBV | `213 / 21` | `338 / 45` (`+24`) | `553 / 120` (`+75`) | `777 / 247` (`+127`) | `1009 / 435` (`+188`) |

- `y=1136` 仅覆盖滑块中段（满量程 `2047`）；`<3s` 唤醒 `slp=0/5/5/0 dbv=32/328 slp_err=0 cpy=0`、`>5s` 唤醒 `slp=0/6/6/0 dbv=32/328 slp_err=0 cpy=0`。

## 主机 C 单测门禁（ASan+UBSan+`-Wall -Wextra -Werror`，`34/34` PASS + Python `5/5` OK + `porting-record` `14/14` + `bk check inputs` `242/242`）

- 新增 Apple ID / NAC / APNs：`test_nuwa_appleid_conf_host`；CI 卫生扫描（放行 4 个受控 Image4 policy `.bin`）`exit 0`；零新增 `-Wno-*`
- 60s `screen_on_idle` 回归（`vendor_boot_ios18_ifpc_appleid_nacd.img`）：`IFPC off=1106/on=792 fail=1`、`BAT 100%/4464mV/ma=0`、`THERM 42.8/42.4/42.6°C`、`WIFI st=17`、`BT st=2`、`AUDIO st=60`、`SPK amps=3 err=0`、`SENS st=5 err=0`、`UFS poison=0/0/0`、`DATA er=0`、`ACM st=1 kb=1/2 pw=0`、`LAST_HANG none`、`crashes=0`

- `tests/`（30 项）：`test_battery_wake_policy_host`、`test_nuwa_audio_guard_host`、`test_nuwa_audio_shutdown_host`、`test_nuwa_bt_sleep_policy_host`、`test_nuwa_button_core_host`、`test_nuwa_charge_policy_host`、`test_nuwa_cpumon_policy_host`、`test_nuwa_ftm5_irq_host`、`test_nuwa_gpu_ledger_host`、`test_nuwa_haptics_host`、`test_nuwa_rest_policy_host`、`test_nuwa_touch_edge_host`、`test_nuwa_wake_ramp_host`、`test_nuwa_backlight_curve_host`、`test_nuwa_power_opt_host`、`test_nuwa_wifi_scan_cursor_host`、`test_nuwa_ufs_async_host`、`test_nuwa_perf_thermal_policy_host`、`test_nuwa_sched_policy_host`、`test_nuwa_baseband_phase1_host`、`test_nuwa_boot_timing_host`、`test_nuwa_thermal_probe_host`、`test_nuwa_ufs_telemetry_host`、`test_nuwa_tlbirange_param_host`、`test_nuwa_pid1_trace_host`、`test_nuwa_net_log_sysctl_host`、`test_nuwa_sensors_wave1_host`、`test_nuwa_camera_wave2_host`、`test_nuwa_baseband_phase2_host`、`test_nuwa_passcode_escape_host`
- `package/tests/`（2 项）：`test_nuwa_panel_ltpo_host`、`test_nuwa_ufs_window_host`
- Python：`scripts/tests/test_nuwa_net_log_objects.py`（5/5 OK）

# nuwa iOS 18.6.2 (`22G100`) 实机验收基线

本文件汇总 `UniXNU-nuwa`（`main` 分支）当前已实机验收通过的基线证据，供 `porting.toml` 稳定引用。历史波次详情保存在 Git 历史中。

## 镜像与构建基线

- 目标机型：Xiaomi 13 Pro (`nuwa` / `SM8550`)，OS 配置：`ios-18.6.2-22G100`（`iPhone14,3` / `D64AP`）
- 当前干净镜像：`.cache/vendor_boot_ios18_wave2_final.img`（`96 MiB`，SHA-256 `4975a2e3c8cfc943eb7761ec4741470277c61503bdfc50ee46a879af4464bb9a`）
- GPU 加速栈：真 `arm64e` `NativeAdrenoMetal`（`CDHash=2546b2ef56b0cc384ee9a82d269ffdd5213e732e`，`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765`）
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

## 主机 C 单测门禁（ASan+UBSan+`-Wall -Wextra -Werror`，12/12 `PASS`）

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

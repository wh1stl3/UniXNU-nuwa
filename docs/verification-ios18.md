# nuwa iOS 18.6.2 (`22G100`) 实机验收基线

本文件汇总 `UniXNU-nuwa`（`main` 分支）当前已实机验收通过的基线证据，供 `porting.toml` 稳定引用。历史波次详情保存在 Git 历史中。

## 镜像与构建基线

- 目标机型：Xiaomi 13 Pro (`nuwa` / `SM8550`)，OS 配置：`ios-18.6.2-22G100`（`iPhone14,3` / `D64AP`）
- 当前干净镜像：`.cache/vendor_boot_ios18_p0_ux_final.img`（`96 MiB`，SHA-256 `8114ce39dd1d9138a72a2b20336b86f34bf31f505589ce5a3191d7df7532e23b`）
- GPU 加速栈：真 `arm64e` `NativeAdrenoMetal`（`CDHash=2546b2ef56b0cc384ee9a82d269ffdd5213e732e`，`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765`）
- 验证槽位：仅 `slot b`（`<nuwa-serial>`，严禁触碰 `slot a`）

## 已实机闭环核心指标

| 子系统 | 关键实机证据 | 状态 |
| --- | --- | --- |
| 显示与 120 Hz | `PANEL mode=120 peak=120Hz sw=1 te=16485->8195us dbv=1242/328 rc=3 slp=0/2/2/0`（`slp_err=0`），`DISP cpy=0`，`SWP2 ok=4448 rej=0`；`1284×2856` 20:9 满屏与 8 条 UI 几何 `text_fixups` | `device-verified` |
| GPU 与多任务 | `LLCC en=1 gpu=4 htw=3 fail=0:0x0:0x0`，`IFPC req=1 st=2`，`GPU5 f0`；#38 多任务卡片（`420v`/`420f` ARM64 NEON BT.709）实图完全不透明锐利 | `device-verified` |
| 触控、边缘防误触与键盘 | `HID st=5 dp=1 poll=0 irq=1 cid=3640 ttw=2/0/6`（亮/熄屏 0 Hz GPIO 25 中断 + 双击亮屏）；#35 10 指状态机 + `FTS_TOUCH_PALM` + 竖屏键盘 `10.0 pt` 对称内缩（`0a90641e`） | `device-verified` |
| 音频与音量记忆 | 纯净 DSP-bypass + `NuwaAudioGuard.h`（`-7/-2 dBFS`），`AUDIO st=60 rc=0 mic=1 ioa2=1/2 vol=100 pk=713`，`SPK amps=3 pll=0 err=0`；#2 `MediaExperience` `1d2ea88 → mov w0, #0` 双冷启 0 px 跳变 | `device-verified` |
| 线性马达 | `HAPTICS st=3 id=277/278 rev=404 err=0 flt=0`（`4 ms` 短击、`10 ms` deadline + 刹车、`VMAX=3600 mV` 6 档平滑钳制、`AUTORES_EN=0`） | `device-verified` |
| 存储与 4K 内存 | UFS 4.0 零拷贝 16/8 槽 `zc=21072/28240 poison=0/0/0 coh=1/1`，`DATA st=2 gib=210 er=0`；#39 `MEM max=10170MB out=15MB pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0` | `device-verified` |
| 网络与蓝牙 | `WIFI st=17 mhi=21 pwr=1 sta=6 bss=4 err=0`（联网系统 App 实况在线）；`BT st=2 drop=0 ibs=8/8` | `device-verified` |
| 电源、充电与休眠 | BC1.2 `0x62` 实测 `4.77V/1.44A/6.86W`；旁路供电与 80% 充电上限已验证；`UCSI st=9 ready=1 err=0`；`SLEEP st=1 phase=1 entries=2 pwr_wakes=2 asleep_ms=79375 spur=0 rc=0 bt_g=1`；`THERM cpu=45.5C gpu=45.9C ddr=45.7C`；`BAT pct=100% mv=4467 ma=18` | `device-verified` |
| 视频硬解 | `QcomIris` VPU30 `VPU st=6 state=2 err=0` | `device-verified` |
| 稳定性 | `crashes=0`、`LAST_HANG none`、`IOKIT busy=0 (quiet)`、`ADDN files=39 wr=1 same=38 fail=0 err=0` | `device-verified` |

## 4 轨 `NUWABIN1` 性能基准（24 MHz XNU 时基 `cat=4`）

| 轨迹 | 活跃帧间隔 | `avg` FPS | `p50` | `p95` | `p99` | `>33.3 ms` |
| --- | --- | --- | --- | --- | --- | --- |
| `home_first` | 457 | `104.35` | `8.27 ms` (`121.0 fps`) | `16.54 ms` | `16.59 ms` | `0` |
| `home_repeat` | 472 | `99.34` | `8.27 ms` (`121.0 fps`) | `16.60 ms` | `33.05 ms` | `0` |
| `settings_first` | 454 | `116.64` | `8.26 ms` (`121.0 fps`) | `8.39 ms` | `24.78 ms` | `0` |
| `settings_repeat` | 494 | `115.41` | `8.26 ms` (`121.0 fps`) | `8.33 ms` | `24.75 ms` | `2` |

## 主机 C 单测门禁（ASan+UBSan+`-Wall -Wextra -Werror`）

- 8/8 自包含主机单测与 2 组带源文件单测均在 `.github/workflows/ci.yml` 中自动化覆盖：
  - `test_battery_wake_policy_host.c`
  - `test_nuwa_audio_guard_host.c`（链接 `package/NuwaCs35l41.c -lm`）
  - `test_nuwa_audio_shutdown_host.c`
  - `test_nuwa_bt_sleep_policy_host.c`
  - `test_nuwa_button_core_host.c`
  - `test_nuwa_charge_policy_host.c`（链接 `package/ShengBattmgr.c`）
  - `test_nuwa_ftm5_irq_host.c`
  - `test_nuwa_haptics_host.c`
  - `test_nuwa_rest_policy_host.c`
  - `test_nuwa_touch_edge_host.c`

# nuwa iOS 18.6.2 (`22G100`) P0 缺陷清零与手感/曲面屏/4K 内存逻辑收口验收（2026-12-28）

- **目标分支**：`UniXNU-nuwa` / `feat/ios-18.6.2-22g100`
- **最终干净镜像**：`.cache/vendor_boot_ios18_p0_ux_final.img`（`96 MiB`，SHA-256 `8114ce39dd1d9138a72a2b20336b86f34bf31f505589ce5a3191d7df7532e23b`）
- **`NativeAdrenoMetal`（`arm64e`）**：`CDHash=2546b2ef56b0cc384ee9a82d269ffdd5213e732e`（`16393792 B`，`sha256=a3d73117518aa588822fbd153f4d6b4c422f45cddfbd931edeaa01bd304b826b`），`OVERLAY_OK entries=39 mach_o_cdhashes=12 air_cache=26234765`
- **设备状态**：`<nuwa-serial>` `slot b` 在线（`100% / 4467 mV / ma=+18 mA` 满电净充），零 `slot a` 触碰

## 一、5 大波次闭环总览

| 编号 | 事项 | 关键改动 | 实机验证结果 |
| --- | --- | --- | --- |
| `#38` | 多任务界面 App 卡片全部透明（P0） | Round 1 修复 `reflectFlags` 与 `sqlsec` / ImageIO 防护；Round 2 放开 `usage=5`；**Round 3** 在 `NativeAdrenoMetalV2.mm` 为只读 `420v`/`420f` 恢复已验证的 ARM64 NEON BT.709 YCbCr→`BGRA8Unorm`（`dispatch_apply(4)` + `IOSurfaceGetSeed` 缓存，`A=255`），`P010` 保持 GPU CSC 路径，同步更新 `patches/native-metal/0005-nuwa-ios18-ycbcr-csc-reflect-sqlsec-imageio.patch` | 单句柄 `COM5` 快速双击 `home` 实图 `snap_w1_r3_switcher.png`：**日历与天气卡片完全不透明、色彩准确、内容锐利** |
| `#2` | 冷启首次调亮度音量条跳回记忆音量（P0） | 反汇编定位 `22G100` `MediaExperience` `dyld_shared_cache_arm64e.07+0x1d2ea88` 调用 `_CMSMDeviceState_ButtonsCanChangeRingerVolume()` 返回 `"Ringtone"`（默认 `~29.3%`）；在 `board.toml` 补丁为 `mov w0, #0`（`00008052`） | `COM5 snap`（`360×800`）双冷启验证：高记忆音量（`~78%`）与低记忆音量（`~12%`）拖动亮度条前后 **0 px 跳变** |
| `#33` | 线性马达手感精调（PM8550B `HAP525_HV`） | `NuwaHapticsCore.h` / `NuwaHapticsProbe.cpp` / `AudioProbe.cpp`：最短脉冲从 `12 ms` 降至 `4 ms`、队列 deadline 收紧至 `10 ms` 并在 `amplitude==0` 时立即刹车、升级 1 周期短击波形（`8000 us` + `BRAKE_EN`）、流式瞬态 `VMAX=3600 mV` + 6 档突发平滑钳制、`AUTORES_EN=0`（对齐原厂 DTBO）、加 `nuwa_spmi_lock()`；保留 `/product/haptics` 三键 | 主机 `test_nuwa_haptics_host.c` `PASS`；实机 `HAPTICS st=3 id=277/278 rev=404 err=0 flt=0` |
| `#35` | 曲面屏边缘防误触与键盘 UI 适配 | `NuwaFtm5Core.h` + `NuwaEdgeFilter.h` + `NuwaFtm5Touch.cpp` + `ShengHidInput-nuwa-edge.patch` 接回 10 指独立状态机、`FTS_TOUCH_PALM (0x04)` 与长短轴透传（暗屏 TTW / GPIO 25 0 Hz 中断不动）；`board.toml` `UIKitCore` 单指令 `fmov d10, #10.0`（`0a90641e`）实现竖屏键盘左右各 **`10.0 pt`** 对称内缩 | 主机 `test_nuwa_touch_edge_host.c` `PASS`；实图 `snap_final_keyboard_10pt.png` 确认 `q`/`p`/`123`/`⌫` 对称内缩入平直区；`HID st=5 dp=1 poll=0 irq=1 cid=3640 ttw=2/0/6` |
| `#39` | 4 KiB 内核 vs 16 KiB 用户态内存逻辑 | `BootWatchdogPolicy.c` 将 `validation_disables=0x11040` 改为 **`0x11060`**（置位 `0x20` `KF_COMPRSV_OVRD`，0 B `BOOT_ARGS` 开销）；`NuwaUsbDebug.cpp` 导出 `pg/comp/kf/cwp`；审计 GPU/VPU SMMU 与 UFS `kMaxPrds=192`（余量充足） | 实机 `MEM max=10170MB out=15MB ref=0 tier=12G bo_cap=256MB pg=4096/4096/4096 comp=2 kf=0x11060 cwp=0` |

## 二、4 轨 `NUWABIN1` 性能基准（24 MHz XNU 时基 `cat=4`）

| 轨迹 | 事件数 | 活跃帧间隔数 | `avg` FPS | `p50` | `p95` | `p99` | `>33.3 ms` |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `home_first` | 462 | 457 | `104.35` | `8.27 ms` (`121.0 fps`) | `16.54 ms` | `16.59 ms` | `0` |
| `home_repeat` | 473 | 472 | `99.34` | `8.27 ms` (`121.0 fps`) | `16.60 ms` | `33.05 ms` | `0` |
| `settings_first` | 464 | 454 | **`116.64`** | `8.26 ms` (`121.0 fps`) | `8.39 ms` | `24.78 ms` | `0` |
| `settings_repeat` | 500 | 494 | **`115.41`** | `8.26 ms` (`121.0 fps`) | `8.33 ms` | `24.75 ms` | `2` |

`COM5 fps` 实时采样：`home_first pk=104.0 avg=98.0`、`home_repeat pk=103.3 avg=99.3`、`settings_first cur=110.5 pk=113.4`、`settings_repeat pk=115.8 avg=102.9`。

## 三、整机健康与零回归核验

- `crashes=0`、`LAST_HANG none`
- `ADDN files=39 wr=1 same=38 fail=0 err=0`
- `PANEL mode=120 peak=120Hz sw=1 te=16485->8195us dbv=1242/328 rc=3 slp=0/2/2/0`（`slp_err=0`）
- `DISP cpy=0`、`SWP2 calls=4448 ok=4448 rej=0`
- `UFS zc=21072/28240 poison=0/0/0 coh=1/1`、`DATA st=2 gib=210 er=0`
- `WIFI st=17 mhi=21 pwr=1 sta=6 bss=4 err=0`、`BT st=2 drop=0 ibs=8/8`
- `AUDIO st=60 rc=0 mic=1 ioa2=1/2 vol=100 pk=713`、`SPK amps=3 pll=0 err=0`、`ADSP st=13 err=0`
- `VPU st=6 state=2 err=0`、`LLCC en=1 gpu=4 htw=3 fail=0:0x0:0x0`、`IFPC req=1 st=2`
- `SLEEP st=1 phase=1 entries=2 pwr_wakes=2 asleep_ms=79375 spur=0 rc=0 bt_g=1`
- `THERM cpu=45.5C gpu=45.9C ddr=45.7C cap=100%/L8`、`BAT pct=100% mv=4467 ma=18`、`IOKIT busy=0 (quiet)`

## 四、离线门禁

- 主机 C ASan+UBSan+`-Wall -Wextra -Werror` 单测（8/8 `PASS`）：
  - `test_nuwa_haptics_host.c` `PASS`
  - `test_nuwa_touch_edge_host.c` `PASS`
  - `test_battery_wake_policy_host.c` `PASS`
  - `test_nuwa_audio_shutdown_host.c` `PASS`
  - `test_nuwa_bt_sleep_policy_host.c` `PASS`
  - `test_nuwa_button_core_host.c` `PASS`
  - `test_nuwa_ftm5_irq_host.c` `PASS`
  - `test_nuwa_rest_policy_host.c` `PASS`
- `drivers/*` 子模块 100% 干净，零新增 `-Wno-*`，零固件/凭证/序列号/MAC/SSID 入 Git。

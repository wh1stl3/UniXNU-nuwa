# `nuwa` iOS 18.6.2 (`22G100`) 11 项实机体验问题修复与验收记录

- **日期**：2026-12-24
- **分支**：`feat/ios-18.6.2-22g100`
- **设备**：`<nuwa-serial>`（`slot b`，`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`）
- **回退锚点**：`backups/ios18-22g100/vendor_boot_b_p2_79d9074d.img`（SHA-256 `79D9074D...7DFD1`）
- **最终验收镜像**：`.cache/vendor_boot_ios18_g12f.img`（SHA-256 `70d0d958be4124e618ee1b19c900f357428046e470f5e34755ad58da26b28f72`）

## 逐项根因、修复与实机证据

| # | 问题 | 根因 | 修复 | 实机验证证据 |
| --- | --- | --- | --- | --- |
| 1 | Wi-Fi 打不开 / 扫不到热点 | 1) `.cache/ios18-runtime/gpuaddon.bin` 缺 WCN7850 固件；2) 借用 iOS 16 `arm64` `unixnu-wpa_supplicant` 缺 `no-container` entitlement 且非 `arm64e` 导致 `sig10` 崩溃循环 | 补齐 `amss.bin`/`board-2.bin`/`m3.bin` 与 `wpa_supplicant.conf` + `launchd.plist` (`org.unixnu.wifi.supplicant`)；在 `macos-vm` 用 `iPhoneOS18.6.sdk` 原生编译并 4 KiB 签名 `arm64e` `unixnu-wpa_supplicant`（`CDHash=b8e9d932...`） | `WIFI st=17 mhi=21 pwr=1 sta=6 bss=10 sc=3 err=0`，实机连上热点获 IP `192.168.1.16` 并正常 ARP 通信，0 崩溃 |
| 2 | 蓝牙打不开 / 扫不到设备 | 缺 `hmtbtfw20.tlv`/`hmtnv20.bin` 及 `22G100` `BlueTool`/`QcaBTType0.dylib`/补丁 `bluetoothd` | 补齐固件并在 `macos-vm` 编译/4 KiB 签名 `22G100` `BlueTool`、`QcaBTType0.dylib` 与补丁 `bluetoothd`（SHA-256 精确匹配），入 `gpuaddon.bin` + `owner-trust.bundle` | `BT st=2 rc=0 baud=3200000 pwr=0x3 tx=249008 rx=83822 inq=16`，实机正常开关并扫描到周围蓝牙设备，0 崩溃 |
| 3 | 音量条置灰无法调 | `board.toml` 缺少 D64AP `22G100` `VirtualAudio` (`AID8004`) 所需的 `[adt.product.audio.u32] acoustic-id = 8004`；`AudioProbe.cpp` 未监听 `output_epoch` 复位 `ioa2OutPos` | 在 `board.toml` 补齐 `acoustic-id = 8004`；`AudioProbe.cpp` 增加 `ioa2OutEpoch` 变化时复位 `ioa2OutPos = 0` | **音量条已恢复可调**（`AUDIO st=60 ioa2=1/21 vol=100`）；外放 `pk=0` 待后续单独排查 `speaker_ring` |
| 4 | 无震动 | 缺 `[adt.product.haptics.u32]` ADT 属性，`AudioProbe.cpp` 未接入 `NativeIOA2ActuatorOps` 与 `sheng_ahs_notifier_start()` | 在 `board.toml` 补齐 `closed-loop=1 / supports-3rd-party-haptics=1 / power-control-features=2`；`AudioProbe.cpp` 接通 `Actuator` 回调与 `AHSFirmwareReadyNotifier`；`NuwaHapticsProbe.cpp` 启动延时 `18s -> 3s` | `HAPTICS st=3 pulses=79 err=0`，实机震动恢复正常 |
| 5 | 系统时间不准 | 持久化 RTC 偏移校验 | 验证 `NuwaRtcPersist` 落盘与重启恢复 | `RTC restored=1 errs=0`，跨重启时间准确（用户确认“时间准确 / rtc正常”） |
| 6 | 亮度曲线与最低亮度黑屏 | `NuwaPanelProbe.cpp` 存在 `pubglite55` 所没有的 `buildEm16PulseCmds` 分支与 8 ms `MDP_BUSY` 忙等；自定义改动引入跳变与低亮问题 | 完整移植 `pubglite55-UniXNU-nuwa/package/AppleARMBacklight.cpp`（仅末尾保留 `nuwa_backlight_get_stats`/`nuwa_backlight_force` 薄包装）；`NuwaPanelCore.h` 对齐 `0xbffu`/`0x5ffu`；`NuwaPanelProbe.cpp` 移除 `buildEm16PulseCmds` 与忙等 | `g12f` `PANEL mode=120 peak=120Hz te_live=8240us dbv=392/328`、`DISP bl=392/392`、**`crashes=0`**（`g12e` 已实测 `req=1296` 拉至 `DBV=31` 零崩溃） |
| 11 | 拖亮度转圈黑屏回锁屏 | `backboardd-2026-12-23-193318.ips` / `backboardd-2026-12-24-035337.ips` 捕获到 `com.apple.CoreBrightness.SliderCommitTelemetry` 抛 `objc_exception_throw`（`SIGABRT`） | 完整移植 `pubglite55-UniXNU-nuwa` `AppleARMBacklight.cpp`（含 `setTimeoutUS(1)`），移除 `NuwaPanelProbe.cpp` `buildEm16PulseCmds` 与忙等 | `g12e` / `g12f` 均 `crashes=0`（无 `backboardd` 崩溃） |
| 7 | 键盘右移/“123”键失灵 & 圆角过大 | `board.toml` `fb-logical-h=2854`（`951.33 pt` 非整数）与 `artwork-device-subtype=2778` 不一致；缺少 `display-corner-radius`；边缘过滤 `48 px` 过宽 | `board.toml` 对齐 `fb-logical-h=2778`（原生 D64AP `1284×2778`），补齐 `display-corner-radius=42pt`、`thin-bezel=1`、`artwork-display-gamut="sRGB"`；`ShengHidInput-nuwa-edge.patch` 将 `kEdgeX/Y` 收缩至 `12 px` | **键盘与“123”键已实机确认正常**（`DPU v0=0ada0282`）；圆角待继续跟进 |
| 8 | 多任务后台 APP 偏色 | 后台 App 快照为 `420f`/`420v` YCbCr IOSurface，`NativeAdrenoMetalV2` 绑定到 Adreno `FMT6_R8_G8B8_2PLANE_420_UNORM` 直接输出原始 `(Y, Cb, Cr)`；设 `bindBiPlanarYCbCr = NO` 则变透明 | 在 `NativeAdrenoMetalV2-ios18.mm` 恢复检测并加入整数 BT.709 YCbCr→`MTLPixelFormatBGRA8Unorm` 转换，重编并 4 KiB 签名（`CDHash=28737a3a...`） | **已实机确认通过**（用户反馈“多任务正常”） |
| 9 | 交互流畅度与 `air-cache` | 核查持久着色器缓存、三缓冲与提前唤醒 | 确认 `/private/var/mobile/Library/Caches/com.apple.backboardd/air-v3` 已落盘 150+ 分桶目录；`board.toml` 已启用 `ca-triple-buffer=1` 与 `ca-free-wakeup=1`；`NativeMetal` 已对齐 `349bfcf`（PR #111/#114/#115） | `FPS cur=119.7 pk=120.1 flips=5490 dir=5490 cpy=0`、`SWP2 ok=5492 rej=0` |

## 离线门禁与全栈回归
- **主机单测**：`package/sensors/tests/test_nuwa_sensors_host.c` 100% `PASS`
- **`bk check inputs --deny-history`**：全部本地输入 `OK`（唯一 `HISTORY` 为历史 `fileset-reference` 基线路径，与此前阶段一致）
- **零新增 `-Wno-*`**：`git diff` 检查为 `0`
- **全栈零回归**：`VPU st=6 state=2`、`PSCI att=157 pd=157 err=0`、`UCSI st=9`、`MEM 9198MB`、`DATA st=2 gib=210 er=0`、`IOKIT busy=0`

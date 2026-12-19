# nuwa 默认息屏休眠 + SM8550 QcomIris VPU30 硬件视频解码报告（2026-12-19）

- **最终固化基线**: `<nuwa-serial>` `slot b`（`BOOT_ARGS = 602 B < 608 B` 零新增默认参数，UEFI 菜单倒计时未改，`d:\Code\PortingiOS\UniXNU/` 只读零脏提交，零 `enuma` 资产跨用）
- **保留能力**: D10 稀疏 Data 卷自动扩容（`gib=210`）、Wi-Fi 重启自动重连（`ip=192.168.1.14`）、本机 `.ipa` 侧载（`IPAInstaller` + `UniXNUAppSync`）、`120 Hz QSEED3Lite`、`NativeMetal`、`QcaBluetooth` A2DP、WCD938x 语音备忘录录/放、FTS 触控与中断按键

---

## 1. 阶段 1：默认真息屏休眠 + 自动锁屏秒唤醒闭环（`fbc80d9`，Scheme B 审查 `PASS`）

### 核心改动与来源登记
- **参考来源**: `pubglite55-UniXNU-nuwa/package/{AppleARMBacklight.cpp,ShengSleep.cpp,ShengSleep.h,tests/sheng_sleep_host.c}`（`BSD-2-Clause-Patent`）、`UniXNU-sheng/package/WifiNet.cpp`（`GPL-2.0-only`）
- **默认策略与防误睡保护**（`package/power/{NuwaSleepPolicy.h,NuwaSleep.cpp,NuwaBacklight.cpp}`）：
  - `platform-sleep` 代码默认置 `1`（保留 `platform-sleep=0` 一键回退，零新增默认 `BOOT_ARGS`）；
  - 当 `bl == 0` 熄屏时下发 OLED 关屏（DCS `0x28/0x10`）、停 DPU VBlank、释放 CPU/GPU OPP 票（`NuwaCpuFreq.cpp`）并进入平台休眠；USB `COM3` DTR/调试连接态合理抑制深睡防止串口自动化锁死（`usb_inh` 计数可观测），纯电池熄屏可靠入睡；
  - 电源键唤醒秒亮背光，自动恢复三星 E6 `120 Hz`（`mode=121`、`TE ~8.25 ms`）、重关 FTS THP（`NuwaTouchProbe.cpp`）并恢复 Wi-Fi MHI M3 收发（`NuwaWifiNet.cpp`）。
- **主机与实机验收**:
  - 主机单测 `setarch x86_64 -R python3 tests/test_nuwa_sleep.py` → **`NUWA_SLEEP_HOST_TESTS_PASS`**；
  - `<nuwa-serial> slot b` 连续 3 轮 `bl 0`（8 s）→ `bl 1024`（3 s）实测：
    - 亮屏静置 `ADSP -11 mA` → 熄屏休眠 `ADSP -195 mA`（省电 **184 mA**）；
    - `WIFI mhi=501`（M3 挂起）→ 唤醒恢复 `WIFI mhi=201 ctl=sess:1/conn:1/disc:0`；
    - `SLEEP entries=3 pwr_wakes=3 wifi_m3=3 usb_inh=3 asleep_ms=29737`、`PANEL mode=121 peak=120Hz sw=5`、`FTS s4/4`、`BT st=7`、`SPK st=3`、`crashes=0`。

---

## 2. 阶段 2：SM8550 QcomIris VPU30 视频硬解（`VideoToolbox` 半虚拟化）

### 核心改动与来源登记
- **参考来源**（已登记于 [package/video/SOURCE.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/video/SOURCE.md)）：
  - `pubglite55-UniXNU-nuwa/drivers/QcomIris/`（`include/*.h`、`src/*.c`、`kernel/IrisMedia.{h,cpp}` `GPL-2.0-only`；`shim/`、`kernel/{VtWire.h,VtHost.cpp,VtParavirt.cpp}` `BSD-2-Clause-Patent`）
  - Linux `v7.3.3`（`d50d994bffa3`，`iris_vpu_buffer.{c,h}`、`iris_hfi_gen{1,2}_defines.h`，`GPL-2.0-only`，由 `QcomIris/tools/fetch-sources.py` SHA-256 校验拉取）
  - `pubglite55-UniXNU-nuwa/package/{QcomRpmh.{h,c},QcomMdt.{h,c},QcomScm.h,AppsSmmuLock.h}` 与 `VideoProbe.cpp` / `VideoToolboxProbe.cpp`
  - `UniXNU-sm8550-common/kits/Sm8550Platform/{Sm8550VideoCc.{h,c},Sm8550AppsSmmu.{h,c}}`（`GPL-2.0-only`）
- **SM8550 VPU30 平台落地**（[NuwaVideoProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/video/NuwaVideoProbe.cpp)）：
  - 默认 `nuwa-vpu=1`（保留 `nuwa-vpu=0` 一键关闭）；
  - `QcomRpmh` 解析 `cmd-db` `aux_data` 将 `kLevelNominal (256)` 映射为硬件 `hlvl` 索引并投票 `mmcx.lvl`、`mxc.lvl`、`MM1`（`rpmh=7`）；
  - `Sm8550AppsSmmu` 映射 VPU `SID 0x1940/0x1947`；`Sm8550VideoCc` 打开视频控制器与时钟域（`cc=0`）；
  - `vpu30_4v.mbn`（`2,306,664 B`，SHA-256 `56c41b7b...`）经 [stage_nuwa_video_addon.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/stage_nuwa_video_addon.py) 打入 `kernel.macho.gpuaddon`（`NGPUADD2`），开机由 `NuwaVideoProbe.cpp` 经 BSD VFS（`vnode_open` / `vnode_getattr` / `vn_rdwr`）加载进 `0x9BB00000`（`0x700000`）PIL 保留区（`uefi-nuwa` `MemoryMapLib.c` `0x8A800000..0xA2A80000`）并完成 TZ `PAS 9` 验签（`fw=0`）；
  - 开机主动执行 `qcom_iris_core_init()` + `SPI 174` HFI 中断自检，仅自检通过后发布 `AppleVideoToolboxParavirtualizationDriver`。
- **iOS 16.7.16（`20H392`）VideoToolbox / `IOSurface` 适配**（[VtHost.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/video/QcomIris/kernel/VtHost.cpp)、[VtParavirt.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/video/QcomIris/kernel/VtParavirt.cpp)）：
  - 核对 `20H392` `dyld_shared_cache_arm64.39` 服务名 `AppleVideoToolboxParavirtualizationDriver`，并在 `VtParavirt.cpp` 配置 `NativeSandboxGrantProcess` 显式白名单（`mediaserverd,VTDecoderXPCService,VTEncoderXPCService,MobileSafari,com.apple.WebKit.WebContent,com.apple.WebKit.GPU,SpringBoard,backboardd,Photos,AVKit`）；
  - 反汇编 `20H392` `kernelcache.decompressed` `IOSurfaceRootUserClient::sMethods`（sel `0x04` / `0x22`），将 `LockResultBytes` 从 iPadOS 27 的 `0xc68` 修正为 `20H392` 实际的 **`0xa68`**，并按 `0x30/0x34/0x38` 与 `0x68 + p * 0x80` 32 位 plane 字段读取 `IOSurface` 基址与步长，彻底解决首轮 `in=2070 out=0` 视频全黑问题。

### 阶段 2 主机与实机验收结果
- **主机 ASan+UBSan 单测**: `setarch x86_64 -R python3 tests/test_nuwa_qcom_iris.py` → **`NUWA_QCOM_IRIS_HOST_TESTS_PASS`**。
- **构建产物**: `bk build` `partial=false`，`payload_mib = 92 MiB`（`vendor-boot-0.bin` 100,663,296 B），`BOOT_ARGS = 602 B`。
- **实机 `<nuwa-serial> slot b` VPU30 自检 + 暖重启 Wi-Fi 自动重连 + H.264/HEVC 真机播放**:
  - 开机硬件自检：`VPU st=6 state=2 err=0 fw=0 rpmh=7 cc=0 irq=1 rec=0 | VTPV st=2/1 op=0 msg=0 ref=0 sess=0 in=0 out=0`（`crashes=0`）；
  - 暖重启后 Wi-Fi 自动重连拿回 `ip=192.168.1.14`（`ctl=sess:1/conn:1/disc:0`、`assoc:1/0/1`）；
  - Safari 打开本地测试页（720p30 H.264 + HEVC 彩条 MP4）播放，人工确认**视频色彩正常**：
    - **`VPU st=6 state=2 err=0 fw=0 rpmh=7 cc=0 irq=463 rec=0`**
    - **`VTPV st=2/1 op=2 msg=598 ref=0 sess=6 in=142 out=142`**（零 SMMU fault、零恢复计数）
    - 系统温控与负载：`THERM cpu=41.2C gpu=41.2C ddr=41.4C`、`LOAD user=13% sys=5% idle=81%`、`crashes=0`；
  - 全栈零回归：`DATA st=2 gib=210 er=0`、`PANEL mode=121 te=8322us`、`VB irq=916 sp=0 flt=0`、`ADSP st=5 mic=7/100/95328`、`SPK st=3`、`BT st=7`、`FTS` 正常、`HAPTICS st=3`、`FLASH st=2`、`APPS staged=5/0`、`crashes=0`。

## 三、后续收口与遗留问题定位（`77defc7` + 本次提交）
- **修复 `NuwaCpuFreq.cpp` 视频/刷新期误锁频（`77defc7`）**：新增 `nuwa_cpufreq_quiet_idle()`（`NuwaCpuFreqPolicy.h`），移除 `maxBigUtil < 120u` 导致抬手后在视频解码/页面刷新期间仍锁死 `d0:307 d1:499 d2:595 L3:307` 的问题；`tests/test_nuwa_cpufreq_policy.py` `6/6 PASS`。
- **定位并修复 120 Hz `verify_swap failed` 画面卡死**：
  - 实机 `COM3 dpu` 确认 `QuartzCore` 在线视频播放时提交双层叠加 swap（`r=2 sm=6 m=7/1/0`、`rej=3099..13784`），被 `NativeLegacyDisplay::validateSwap()` 单层校验拒绝；
  - 在 `NuwaLegacyDisplay.cpp` 强制设置 `IOMFBNumLayers = 1`（`nl=4294967295->1`，支持 `nuwa-fb-layers` 覆盖），并在 `xpc/launchd.plist` 为 `backboardd` 注入 `EnvironmentVariables: {"CA_DISABLE_DETACHED": "1"}`（4 KiB 独立重签并入 `kernel.macho.trustcache`），实机播放哔哩哔哩期间 **`SWAP ok=1367..3480 rej=0`**，彻底消除拒帧卡死。
- **补齐 `COM3` 视频与交换诊断**：`NuwaVideoProbe.cpp` 新增 `nuwa_video_diag_dump`（`COM3 vpu` 输出 `IRIS` 统计、`VT_TR[0..7]`、`FW_ERR` 与 `VtHost` `dir=<direct>/<copies>` / `e=` / `d=`）；`NuwaUsbDebug.cpp` + `apply_nuwa_dpu_scaler.py` 新增 `COM3 dpu` `SWAP` 拒帧字段遥测。
- **已恢复 `NativeAdrenoMetal.bundle` 原始 YCbCr 路径（`c2451cad...`）并收口**：
  - **遗留问题 1（在线视频/哔哩哔哩偏色）**：Adreno `FMT6_R8_G8B8_2PLANE_420_UNORM` 输出原始 YCbCr 而无硬件 YUV→RGB 矩阵（纯通道 swizzle 无法消除偏色，而对 `MTLPixelFormat 500..505` 返回 `nil` 会导致全黑），需后续在 `VtHost.cpp` 做 CPU NV12→BGRA 转换或在 `NativeMetal` 采样路径补 YCbCr→RGB 矩阵；
  - **遗留问题 2（网页视频音频持续播放后卡住）**：即使 `SWAP rej=0`，哔哩哔哩网页播放多秒后音频仍会卡住；进一步验证「视频开始播放后杀掉 Safari，音频仍在播放直到到达相同卡点才停」，确认音频卡顿与 Safari/WebKit 渲染及 `VtHost` 画面通路无关，属 `mediaserverd` / `mediaparserd` 侧音频缓冲（预取的音频数据耗尽后不再续供/解析停滞）问题，后续从 `mediaparserd` 取数/网络流与 `AudioQueue` 供给链路排查。
  - 最终基线：`<nuwa-serial> slot b`、`BOOT_ARGS = 602 B < 608 B`、`crashes=0`、`VPU st=6 state=2 err=0`、`SWAP rej=0`、`DATA gib=210`、`WIFI st=12`。

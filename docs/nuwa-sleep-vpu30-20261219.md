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

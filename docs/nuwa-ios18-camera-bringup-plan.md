# nuwa (SM8550) iOS 18.6.2 (`22G100`) 摄像头分阶段实施方案

- **设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740，`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`）
- **状态**：Phase 0 / 0B / 1b 实机验收通过（前摄 `OV32C 0x563243` + 主摄 `IMX989 0x0989` 真实 Chip ID 已读通）；**Phase 3 前摄 `OV32C` 实时预览 + 前后摄 `4032×3024` 拍照保存至 `Photos.app` 已实机验收通过（`875f64e` + `9eaa56e`，`crashes=0`）**；剩余取景框缩框/前摄帧率画质调优/后摄 `IMX989` 实流切换已统一记为待办（详见 [nuwa-ios18-camera-verification.md](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/docs/nuwa-ios18-camera-verification.md)）。
- **日期**：2026-12-26

---

## 一、开源参考来源与许可归属

| 参考仓 / 文件 | 开源许可 | 可复用设计 | 硬边界 |
| --- | --- | --- | --- |
| `pubglite55-UniXNU-nuwa/camera/NuwaCameraFill.h` | `BSD-2-Clause-Patent` | 纯 C NV12/BGRA `IOSurface` 帧填充与 stride/padding 单测设计 | 仅作架构参考，不跨仓直接拷贝二进制 |
| `pubglite55-UniXNU-nuwa/camera/NuwaIspCapture.m` | `BSD-2-Clause-Patent` | `H13ISP.mediacapture` 插件的 `FigCaptureDevice` + `FigCaptureStream` `CMBaseObject` vtable 及 `22G100` arm64e PAC diversity | 需通过独立签名与 `owner-trust.bundle` 验收 |
| `pubglite55-UniXNU-nuwa/package/NuwaCamera{Probe,Service}.cpp` | `BSD-2-Clause-Patent` | 发布 IOKit `AppleH13CamIn` 与 `IODeviceTree:/arm-io/isp`（`camera-front=1`, `camera-rear=1`） | 门控默认关闭，不破坏主线 `cameracaptured` 静音基线 |
| `Kerfand-UniXNU-fuxi/package/FuxiCamSensorProbe.cpp`（源自 `scyx2611/fuxi-ios`） | `BSD-2-Clause-Patent` / `MIT` | SM8550 TLMM 开漏 bit-bang I2C 探测流程、逐路电源轨投票、共享轨（`bob`/`ldob14`/`ldob16`/`ldoc2`）永不关闭安全原则 | **严禁照搬 `fuxi` 传感器型号、GPIO 引脚或电压值** |

---

## 二、SM8550 同 SoC 硬件差异对照（`nuwa` vs `fuxi`）

| 镜头 | Xiaomi 13 Pro (`nuwa`) | Xiaomi 13 (`fuxi`) | 对齐要求 |
| --- | --- | --- | --- |
| 主摄 (Wide) | Sony **IMX989**（1 英寸） | Sony IMX800 | **必须从 `nuwa` 原厂实机 `dtbo` / `vendor` DT 提取**精确 CCI/I2C 引脚、MCLK、reset 与 PMIC 电压 |
| 超广角 (Ultra) | Samsung **S5KJN1** | OV13B10 | 同上，禁止猜电压上电 |
| 长焦 (Tele) | Samsung **S5KJN1**（浮动对焦） | S5K3K1 | 同上，禁止猜电压上电 |
| 前摄 (Front) | OmniVision **OV32C** | OV32C | 仅可对照协议，引脚/电源轨仍以 `nuwa` `dtbo` 为准 |

> **安全硬边界**：参考 `fuxi` 早期 `r33x` 教训——同时对 12 路猜测电压的电源轨投票曾导致整机硬复位。在完成 `nuwa` 原厂 `dtbo` 离线提取并逐路核实电压/引脚之前，**严禁在实机上向任何猜测的摄像头 PMIC 轨或 WL2866D 寄存器下发上电写入**。

---

## 三、从 `nuwa` 原厂刷机包提取的精确硬件参数（已完成 Phase 0！）

来源（仅本地只读解包至 `.cache/nuwa-stock-dtbo/`，**零入 Git**）：  
`D:\Androidphonestuff\nuwa-ota_full-OS4.0.2.0.XMBCNXM-user-17.0-181df98945\payload.bin` → `dtbo.img`（`16.00 MiB`，57 个 overlay）→ **`entry_44_id0_rev0.dts`**（`model = "Qualcomm Technologies, Inc. 8550 nuwa"`）。

已固化至纯 C 头文件 [NuwaCamProbeCore.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/NuwaCamProbeCore.h)：

| 镜头 (`cell-index`) | 型号 | CCI 总线/Master | `MCLK` GPIO (`19.2 MHz`) | `RESET` GPIO | `gpio-regulator` (固定电压) | `cam_vio` | `cam_vdig` | `cam_vana` | `cam_vaf` / `custom` | `cam_bob` |
| --- | --- | --- | ---: | ---: | --- | --- | --- | --- | --- | --- |
| **Wide** (`0`) | IMX989 | `cam_cci0` / `m1` | `102` | `118` | GPIO `69` (`2900 mV`), GPIO `66` (`1800 mV`), GPIO `6` (`5000 mV`, `wide_ois_vaf`) | `L5M` (`ldom5`) | `L2M` (`ldom2`) | GPIO `69` | `L14B` (`ldob14`) | `BOB2` (`2704/2720 mV`) |
| **Front** (`1`) | OV32C | `cam_cci1` / `m1` | `104` | `120` | —（纯 PMIC，**Phase 1 首选**） | `L5M` (`ldom5`) | `L1M` (**`1104 mV`**) | `L3M` (`ldom3`) | — | — |
| **Ultra** (`2`) | S5KJN1 | `cam_cci1` / `m0` | `101` | `117` | GPIO `91` (`2800 mV`) | `L5M` (`ldom5`) | `L1C` (`ldoc1`) | GPIO `91` | — | `BOB2` (`2704/2720 mV`) |
| **Tele** (`3`) | S5KJN1 | `cam_cci0` / `m0` | `103` | `119` | GPIO `57` (`2800 mV`) | `L5M` (`ldom5`) | `L2C` (`ldoc2`) | GPIO `57` | `L16B` (`ldob16`) | `BOB2` (`2704/2720 mV`) |

> **Phase 0B 全量核实（2026-12-25，`vendor_boot_b.img` 基础 `kalama` DTB `base_03.dts` + `entry_44_id0_rev0.dts`）**：
> - `nuwa` 4 颗摄像头的 `MCLK`/`RESET`/`AVDD` GPIO、CCI I2C SDA/SCL、CSIPHY 索引、SMMU SID 与全部 PMIC 默认电压已 **100% 实锤**：
>   - `BOB2 (bobb2)` = `2720 mV`（共享）、`L14B (ldob14)` = `3200 mV`（共享）、`L16B (ldob16)` = `2800 mV`（共享）
>   - `L1M (ldom1)` = **`1104 mV`**（DTBO 覆写）、`L2M (ldom2)` = `1056 mV`、`L3M (ldom3)` = `2800 mV`、`L5M (ldom5)` = `1800 mV`（共享）
>   - `L1C (ldoc1)` = `1056 mV`、`L2C (ldoc2)` = `1056 mV`（共享）、`L1E (ldoe1)` = `880 mV`（共享）、`L3E (ldoe3)` = `1200 mV`（共享）
> - **`csiphy-sd-index` 与 `fuxi` 不同（严禁照搬）**：`wide(IMX989)=2`、`front(OV32C)=4`、`ultra(S5KJN1)=5`、`tele(S5KJN1)=3`。
> - **CCI I2C 引脚**：`CCI0(0xac15000)` m1=`112/113`(wide)、m0=`114/115`(tele)；`CCI1(0xac16000)` m1=`208/209`(front)、m0=`110/111`(ultra)。
> - **SMMU / IFE-Lite0 / CSID-Lite0**：`msm_cam_smmu_ife iommus=<0x3e 0x800 0x20>`（SID `0x800`/`0x820`），`csid-lite0@0x0acca000`，`ife-lite0@0x0accb000`，`cam_cc@0x0ade0000`（`titan_top_gdsc@0xadf4058`）。
> - `nuwa` 使用直连 `gpio-regulator@0..4` 而非外部 `WL2866D` I2C PMIC。

---

## 四、分阶段实施路线图

### Phase 0：原厂 DTBO 离线参数提取（已完成）
- 已从 `OS4.0.2.0.XMBCNXM` `payload.bin` 提取 `dtbo.img` 并反编译 `entry_44_id0_rev0.dts`。
- 剩余小项：从 `vendor_boot` 基础 `kalama` DTB 补齐 `ldom2/3/5`、`ldoc1/2`、`ldob14/16` 默认 mV。

### Phase 1：最小传感器 ID 探测（**已实机验收通过，`3d935e9`**）
- [NuwaCamProbeCore.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/NuwaCamProbeCore.h) + [NuwaCamSensorProbe.cpp](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/NuwaCamSensorProbe.cpp) 已修复 3 项 SM8550 关键细节：`branchOn` 硬件门控 bit 1、`pinCtl` eGPIO bit 11/12、`voteCamRail` 原子 `[mv, mode, 1]` 投票。
- 实机验证（`.cache/vendor_boot_ios18_cam_p1.img`，SHA-256 `089cc6d7…fd89`）：
  - `CAM_DONE_AT=49.6s`
  - `CAM st=2 f:11111/1=563243[] w:11111/1=989[] u:11111/0=0[] t:11111/0=0[]`
  - 前摄 **OV32C (`0x563243`)** 与主摄 **IMX989 (`0x0989`)** 均上电并读回真实硬件 Chip ID，`ADDN files=38 wr=12 same=26 fail=0`，`crashes=0`，全栈外设零回归。
  - 超广角/长焦 `S5KJN1` 总线空闲但 `0x2d` 未应答（不阻塞 Phase 2/3/4 前/主摄打通，后续排查）。

### Phase 2 / 3：`AppleH13CamIn` + `H13ISP.mediacapture` + `OV32C` 实流 DMA（**已构建并首启通过，`1cd7ebf`**）
- 修复 [build-nuwa-legacy-display-27.py](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/scripts/build-nuwa-legacy-display-27.py) 中 `NuwaCameraService.late.o` 未做 `_late_transform_macho` 转换导致的双重 `OSMetaClass` 注册挂死（已核实 `contains __mod_init_func: False`）。
- 已生成 [NuwaCamRegs.h](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/package/NuwaCamRegs.h)（`kCsiphySm8550[100]`、`kOv32cInit[1614]`、`kOv32cMode2[71]`），合入 SM8550 `CAMPLL0`/`CSIPHY4`/`CSID-Lite780`/`VFE-Lite0` + `SmmuBypass`（`0x800/0x820`）+ `16 MiB` DMA + `OV32C` 自动曝光线程，及 [NuwaIspCapture.m](file:///d:/Code/PortingiOS/nuwa/UniXNU-nuwa/camera/NuwaIspCapture.m) live DMA 桥接与 Bayer RAW10 → NV12/NV12-10bit/BGRA 去马赛克。
- `macos-vm` 零警告编出并 4 KiB 签名新版 `H13ISP.mediacapture`（`205488 B`，`cdhash=1cbd0618e6c77f1e1a93cc61b6ddf191033338ba`），更新本地 `gpuaddon.bin`（38 项）与 `owner-trust.bundle`（19 modules）。
- 实机首启验证（`.cache/vendor_boot_ios18_cam_p3_live.img`，SHA-256 `69ca34cd…abd9`）：
  - `COM3_UP=24.9s`、**`59 cameracaptured` 正常运行**、`ADDN files=38 wr=1 same=37 fail=0`
  - `AUDIO st=60 rc=0`、`SPK amps=3 err=0`、`WIFI st=17 sta=6`（`192.168.1.6`）、`BT st=2`、`VPU st=6 state=2`、`DATA st=2 gib=210 er=0`、`IOKIT busy=0`、`crashes=0`
  - 因启动后 **`BAT pct=33% mv=3693 ma=-1990`（< 35% 硬红线）**，已安全停回 `fastboot`（`slot b`），待充电恢复后立即完成 `Camera.app` 实时预览与拍照落盘 `Photos` 验收及 Phase 4（后摄 `IMX989` 切换）。

### Phase 3：CameraUI / CoreImage 与 ISP 调优
- 验证系统相机 App（`Camera.app`）预览、前后摄切换、拍照保存至 `Photos`、录像对接 `QcomIris` VPU30 硬编/硬解。
- 视实测情况补齐 AWB / AE / 对焦（actuator CCI）与镜头畸变/色彩矩阵（`CoreImage` 补丁）。

---

## 四、当前主线保护验证
- 当前 `BOOT_ARGS` 与 `BootWatchdogPolicy.c` 保持 `com.apple.cameracaptured` 禁用状态，对 `nuwa` 日常音频/Wi-Fi/蓝牙/120Hz/VPU30/温控 **零影响、零回归**。
- 仓库内**零闭源摄像头固件、零 `.bundle`/`.dylib` 二进制入 Git**。

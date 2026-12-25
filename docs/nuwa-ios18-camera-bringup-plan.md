# nuwa (SM8550) iOS 18.6.2 (`22G100`) 摄像头分阶段实施方案

- **设备**：Xiaomi 13 Pro（`nuwa`，SM8550 / Adreno 740，`iPhone14,3` / `D64AP` / iOS 18.6.2 `22G100`）
- **状态**：离线架构对齐完成；Phase 1 探测保持**默认关闭门控**（`nuwa-cam-probe=1` 显式开启，零默认 `BOOT_ARGS` 变动）
- **日期**：2026-12-25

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

## 三、分阶段实施路线图

### Phase 0：原厂 DTBO 离线参数提取（前置门禁）
1. 在 Recovery 或 Android 侧只读提取 `nuwa` 原厂 `dtbo`（绝不写入分区），反编译得到 `qcom,cam-sensor*` 节点。
2. 逐镜头整理并固化到 `nuwa` 头文件（含出处注释）：
   - `i2c-freq-mode`、TLMM SDA/SCL GPIO 编号；
   - `mclk` GPIO 与频率（通常 24 MHz）、`reset` / `avdd` / `dvdd` / `vio` GPIO；
   - RPMh/PMIC 电源轨名（`bobb*`/`ldob*`/`ldoc*`/`ldom*`）、精确 mV 电压与上电时序延迟；
   - 预期 Chip ID 寄存器地址与值。

### Phase 1：最小传感器 ID 探测（默认关闭门控 `nuwa-cam-probe=1`）
- **文件规划**：`package/NuwaCamSensorProbe.cpp`（纯探测，默认关闭，不改 `BOOT_ARGS`）。
- **安全机制**：
  - 仅在显式传递 `nuwa-cam-probe=1` 时启动；
  - 从最简单的单摄开始（优先前摄 `OV32C`），**逐路投票电源轨**；
  - 共享电源轨一旦拉起永不关闭；
  - 使用 TLMM 开漏 I2C 读取传感器 Chip ID（无需提前点亮复杂 CCI/Titan 时钟）；
  - 导出 `CAM st=<stage> id=0x<chipid> err=<rc>` 到 `COM3 status`，确保零回归。

### Phase 2：`AppleH13CamIn` + `H13ISP.mediacapture` 管线
- 移植 `AppleH13CamIn` IOKit 服务（默认关闭，仅 `camera=1` 开启），在 `IODeviceTree:/arm-io/isp` 发布 `camera-front=1` / `camera-rear=1`。
- 将 `NuwaIspCapture.m` 编译为 `H13ISP.mediacapture`（4 KiB 签名并写入 `owner-trust.bundle` 与 `gpuaddon.bin`）。
- 先验 Mock 管线（`PortTypeFront` 纯白 / `PortTypeBack` 纯蓝 `30 fps` `IOSurface` NV12/BGRA），再接入真实传感器 CSIPHY/IFE/ICP 帧流。
- 注意：`BootWatchdogPolicy.c` 当前为控温已禁用 `com.apple.cameracaptured`，进入 Phase 2 时按 `camera=1` 动态放开。

### Phase 3：CameraUI / CoreImage 与 ISP 调优
- 验证系统相机 App（`Camera.app`）预览、前后摄切换、拍照保存至 `Photos`、录像对接 `QcomIris` VPU30 硬编/硬解。
- 视实测情况补齐 AWB / AE / 对焦（actuator CCI）与镜头畸变/色彩矩阵（`CoreImage` 补丁）。

---

## 四、当前主线保护验证
- 当前 `BOOT_ARGS` 与 `BootWatchdogPolicy.c` 保持 `com.apple.cameracaptured` 禁用状态，对 `nuwa` 日常音频/Wi-Fi/蓝牙/120Hz/VPU30/温控 **零影响、零回归**。
- 仓库内**零闭源摄像头固件、零 `.bundle`/`.dylib` 二进制入 Git**。
